#include <nlohmann/json.hpp>
#include <cmath>
#include <type_traits>

#include "Anchor.h"
#include "soh/Enhancements/nametag.h"
#include "soh/ObjectExtension/ObjectExtension.h"

extern "C" {
#include "macros.h"
#include "variables.h"
#include "functions.h"
extern PlayState* gPlayState;
}

// MARK: - Overrides

void Anchor::Enable() {
    Network::Enable(CVarGetString(CVAR_REMOTE_ANCHOR("Host"), "anchor.hm64.org"),
                    CVarGetInteger(CVAR_REMOTE_ANCHOR("Port"), 43383));
    ownClientId = CVarGetInteger(CVAR_REMOTE_ANCHOR("LastClientId"), 0);
    roomState.ownerClientId = 0;
}

void Anchor::Disable() {
    Network::Disable();

    ResetFullSync();
    clients.clear();
    RefreshClientActors();
}

void Anchor::OnConnected() {
    SendPacket_Handshake();
    RegisterHooks();

    if (IsSaveLoaded()) {
        SendPacket_RequestTeamState();
    }
}

void Anchor::OnDisconnected() {
    RegisterHooks();
}

void Anchor::ProcessOutgoingPackets() {
    // Copy all queued packets while holding the lock, then send them after releasing
    std::queue<nlohmann::json> packetsToSend;
    {
        std::lock_guard<std::mutex> lock(outgoingPacketQueueMutex);
        packetsToSend.swap(outgoingPacketQueue);
    }

    // Send packets without holding the lock
    while (!packetsToSend.empty()) {
        nlohmann::json payload = packetsToSend.front();
        packetsToSend.pop();

        if (!payload.contains("quiet")) {
            SPDLOG_DEBUG("[Anchor] Sending payload:\n{}", payload.dump());
        }
        Network::SendJsonToRemote(payload);
    }
}

void Anchor::SendJsonToRemote(nlohmann::json payload) {
    if (!isConnected) {
        return;
    }

    payload["clientId"] = ownClientId;
    if (!payload.contains("quiet")) {
        SPDLOG_DEBUG("[Anchor] Queuing payload:\n{}", payload.dump());
    }

    if (payload["type"] == HANDSHAKE) {
        Network::SendJsonToRemote(payload);
        return;
    }

    // Queue the packet to be sent on the network thread
    std::lock_guard<std::mutex> lock(outgoingPacketQueueMutex);
    outgoingPacketQueue.push(payload);
}

void Anchor::OnIncomingJson(nlohmann::json payload) {
    // If it doesn't contain a type, it's not a valid payload
    if (!payload.contains("type")) {
        return;
    }

    // If it's not a quiet payload, log it
    if (!payload.contains("quiet")) {
        SPDLOG_DEBUG("[Anchor] Received payload:\n{}", payload.dump());
    }

    std::string packetType = payload["type"].get<std::string>();

    // Ignore packets from mismatched clients, except for ALL_CLIENT_STATE, UPDATE_CLIENT_STATE, and PLAYER_UPDATE
    if (packetType != ALL_CLIENT_STATE && packetType != UPDATE_CLIENT_STATE && packetType != PLAYER_UPDATE) {
        if (payload.contains("clientId")) {
            uint32_t clientId = payload["clientId"].get<uint32_t>();
            if (clients.contains(clientId) && clients[clientId].clientVersion != clientVersion) {
                return;
            }
        }
    }

    // Queue all packets to be processed on the game thread
    std::lock_guard<std::mutex> lock(incomingPacketQueueMutex);
    incomingPacketQueue.push(payload);
}

void Anchor::ProcessIncomingPacketQueue() {
    // Copy all queued packets while holding the lock, then process them after releasing
    std::queue<nlohmann::json> packetsToProcess;
    {
        std::lock_guard<std::mutex> lock(incomingPacketQueueMutex);
        packetsToProcess.swap(incomingPacketQueue);
    }

    // Process packets without holding the lock
    while (!packetsToProcess.empty()) {
        nlohmann::json payload = packetsToProcess.front();
        packetsToProcess.pop();

        std::string packetType = payload["type"].get<std::string>();

        isProcessingIncomingPacket = true;

        try {
            // packetType here is a string so we can't use a switch statement
            if (packetType == "FULLSYNC_SCENE_AUTHORITY")
                HandlePacket_FullSyncAuthority(payload);
            else if (packetType == "FULLSYNC_GOHMA_STATE" || packetType == "FULLSYNC_GOHMA_HIT")
                HandlePacket_FullSyncGohma(payload, packetType == "FULLSYNC_GOHMA_HIT");
            else if (packetType == "FULLSYNC_LARVA_STATE" || packetType == "FULLSYNC_LARVA_HIT")
                HandlePacket_FullSyncLarva(payload, packetType == "FULLSYNC_LARVA_HIT");
            else if (packetType == ALL_CLIENT_STATE)
                HandlePacket_AllClientState(payload);
            else if (packetType == DAMAGE_PLAYER)
                HandlePacket_DamagePlayer(payload);
            else if (packetType == DISABLE_ANCHOR)
                HandlePacket_DisableAnchor(payload);
            else if (packetType == ENTRANCE_DISCOVERED)
                HandlePacket_EntranceDiscovered(payload);
            else if (packetType == GAME_COMPLETE)
                HandlePacket_GameComplete(payload);
            else if (packetType == GIVE_ITEM)
                HandlePacket_GiveItem(payload);
            else if (packetType == OCARINA_SFX)
                HandlePacket_OcarinaSfx(payload);
            else if (packetType == PLAYER_UPDATE)
                HandlePacket_PlayerUpdate(payload);
            else if (packetType == PLAYER_SFX)
                HandlePacket_PlayerSfx(payload);
            else if (packetType == UPDATE_TEAM_STATE)
                HandlePacket_UpdateTeamState(payload);
            else if (packetType == REQUEST_TEAM_STATE)
                HandlePacket_RequestTeamState(payload);
            else if (packetType == REQUEST_TELEPORT)
                HandlePacket_RequestTeleport(payload);
            else if (packetType == SERVER_MESSAGE)
                HandlePacket_ServerMessage(payload);
            else if (packetType == SET_CHECK_STATUS)
                HandlePacket_SetCheckStatus(payload);
            else if (packetType == SET_FLAG)
                HandlePacket_SetFlag(payload);
            else if (packetType == TELEPORT_TO)
                HandlePacket_TeleportTo(payload);
            else if (packetType == UNSET_FLAG)
                HandlePacket_UnsetFlag(payload);
            else if (packetType == UPDATE_BEANS_COUNT)
                HandlePacket_UpdateBeansCount(payload);
            else if (packetType == UPDATE_CLIENT_STATE)
                HandlePacket_UpdateClientState(payload);
            else if (packetType == UPDATE_ROOM_STATE)
                HandlePacket_UpdateRoomState(payload);
            else if (packetType == UPDATE_DUNGEON_ITEMS)
                HandlePacket_UpdateDungeonItems(payload);
        } catch (const std::exception& e) {
            SPDLOG_ERROR("[Anchor] Exception while processing incoming packet {}", e.what());
            SPDLOG_ERROR("[Anchor] Packet: {}", payload.dump());
        }

        isProcessingIncomingPacket = false;
    }
}

// MARK: - Misc/Helpers

// Kills all existing anchor actors and respawns them with the new client data

struct DummyPlayerClientId {
    uint32_t clientId = 0;
};
static ObjectExtension::Register<DummyPlayerClientId> DummyPlayerClientIdRegister;

uint32_t Anchor::GetDummyPlayerClientId(const Actor* actor) {
    const DummyPlayerClientId* clientId = ObjectExtension::GetInstance().Get<DummyPlayerClientId>(actor);
    return clientId != nullptr ? clientId->clientId : 0;
}

void Anchor::SetDummyPlayerClientId(const Actor* actor, uint32_t clientId) {
    ObjectExtension::GetInstance().Set<DummyPlayerClientId>(actor, DummyPlayerClientId{ clientId });
}

void Anchor::RefreshClientActors() {
    if (!IsSaveLoaded()) {
        return;
    }

    Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_NPC].head;

    while (actor != NULL) {
        if (actor->id == ACTOR_EN_OE2 && actor->update == DummyPlayer_Update) {
            NameTag_RemoveAllForActor(actor);
            Actor_Kill(actor);
        }
        actor = actor->next;
    }

    for (auto& [clientId, client] : clients) {
        if (!client.online || client.self) {
            continue;
        }

        spawningDummyPlayerForClientId = clientId;
        // We are using a hook `ShouldActorInit` to override the init/update/draw/destroy functions of the Player we
        // spawn We quickly store a mapping of "index" to clientId, then within the init function we use this to get the
        // clientId and store it on player->zTargetActiveTimer (unused s32 for the dummy) for convenience
        auto dummy =
            Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_PLAYER, client.posRot.pos.x, client.posRot.pos.y,
                        client.posRot.pos.z, client.posRot.rot.x, client.posRot.rot.y, client.posRot.rot.z, 0);
        client.player = (Player*)dummy;
    }
    spawningDummyPlayerForClientId = 0;
}

bool Anchor::IsSaveLoaded() {
    if (gPlayState == nullptr) {
        return false;
    }

    if (GET_PLAYER(gPlayState) == nullptr) {
        return false;
    }

    if (gSaveContext.fileNum < 0 || gSaveContext.fileNum > 2) {
        return false;
    }

    if (gSaveContext.gameMode != GAMEMODE_NORMAL) {
        return false;
    }

    return true;
}

// FullSync game-thread state. Leases time out rather than freezing actors
// indefinitely when the server or current scene owner disappears.
void Anchor::ResetFullSync() {
    fullSyncSceneOwner = 0;
    fullSyncSceneEpoch = 0;
    fullSyncPollFrames = 19;
    fullSyncLeaseAge = 1000;
    fullSyncGohmaAge = 1000;
    fullSyncScene = -1;
    fullSyncRoom = -1;
    fullSyncSeed = 0;
    ResetFullSyncCombat();
}

void Anchor::ResetFullSyncCombat() {
    fullSyncGohmaAge = 1000;
    fullSyncGohmaHits = {};
    for (int i = 0; i < 3; ++i) {
        fullSyncLarvaAges[i] = 1000;
        fullSyncLarvaHits[i] = {};
    }
}

void Anchor::PollFullSyncAuthority() {
    if (!IsSaveLoaded() || !roomState.syncItemsAndFlags ||
        !CVarGetInteger(CVAR_REMOTE_ANCHOR("FullSyncAuthority"), 0)) {
        ResetFullSync();
        return;
    }
    if (fullSyncScene != gPlayState->sceneNum || fullSyncRoom != gPlayState->roomCtx.curRoom.num) {
        ResetFullSync();
        fullSyncScene = gPlayState->sceneNum;
        fullSyncRoom = gPlayState->roomCtx.curRoom.num;
    }
    for (auto& [id, client] : clients) if (client.fullSyncPoseAge < 1000) ++client.fullSyncPoseAge;
    if (fullSyncLeaseAge < 1000) ++fullSyncLeaseAge;
    if (fullSyncGohmaAge < 1000) ++fullSyncGohmaAge;
    for (auto& age : fullSyncLarvaAges) if (age < 1000) ++age;
    if (++fullSyncPollFrames < 20) return;
    fullSyncPollFrames = 0;
    SendPacket_UpdateClientState();
    SendJsonToRemote({ { "type", "FULLSYNC_REQUEST_SCENE_AUTHORITY" }, { "quiet", true } });
}

void Anchor::HandlePacket_FullSyncAuthority(const nlohmann::json& payload) {
    if (!IsSaveLoaded() || !roomState.syncItemsAndFlags ||
        !CVarGetInteger(CVAR_REMOTE_ANCHOR("FullSyncAuthority"), 0) ||
        payload.at("version").get<int>() != 1) return;
    const auto localState = PrepClientState();
    if (payload.at("scene") != localState.at("sceneNum") ||
        payload.at("room") != localState.at("curRoomNum") ||
        payload.at("seed") != localState.at("seed")) return;
    const auto owner = payload.at("owner").get<uint64_t>();
    const auto epoch = payload.at("epoch").get<uint64_t>();
    if (owner != fullSyncSceneOwner || epoch != fullSyncSceneEpoch) {
        ResetFullSyncCombat();
    }
    fullSyncScene = gPlayState->sceneNum;
    fullSyncRoom = gPlayState->roomCtx.curRoom.num;
    fullSyncSeed = payload.at("seed").get<uint32_t>();
    fullSyncSceneOwner = owner;
    fullSyncSceneEpoch = epoch;
    fullSyncLeaseAge = 0;
}

int Anchor::FullSyncRole(PlayState* play) {
    if (!isConnected || !play || play != gPlayState || !IsSaveLoaded() ||
        !roomState.syncItemsAndFlags || !CVarGetInteger(CVAR_REMOTE_ANCHOR("FullSyncAuthority"), 0) ||
        !fullSyncSceneOwner || !ownClientId || fullSyncLeaseAge > 80 ||
        fullSyncScene != play->sceneNum || fullSyncRoom != play->roomCtx.curRoom.num) return FULLSYNC_LOCAL;
    return fullSyncSceneOwner == ownClientId ? FULLSYNC_OWNER : FULLSYNC_REPLICA;
}

bool Anchor::FullSyncScopeMatches(const nlohmann::json& payload) {
    return FullSyncRole(gPlayState) != FULLSYNC_LOCAL &&
           payload.at("version") == 1 && payload.at("scene") == fullSyncScene &&
           payload.at("room") == fullSyncRoom && payload.at("seed") == fullSyncSeed &&
           payload.at("epoch") == fullSyncSceneEpoch;
}

nlohmann::json Anchor::MakeFullSyncPacket(const char* kind) {
    return { { "type", kind }, { "version", 1 }, { "scene", fullSyncScene },
             { "room", fullSyncRoom }, { "seed", fullSyncSeed }, { "epoch", fullSyncSceneEpoch },
             { "quiet", true } };
}

// Parse only finite, bounded numbers; never deserialize arbitrary actor memory.
template <typename T>
static bool ReadFullSyncNumber(const nlohmann::json& j, T& value, double low, double high) {
    if (!j.is_number()) return false;
    if constexpr (std::is_integral_v<T>) {
        if (!j.is_number_integer()) return false;
    }
    const double n = j.get<double>();
    if (!std::isfinite(n) || n < low || n > high) return false;
    value = static_cast<T>(n);
    return true;
}

template <typename T, size_t N>
static bool ReadFullSyncArray(const nlohmann::json& j, T (&values)[N], double low, double high) {
    if (!j.is_array() || j.size() != N) return false;
    for (size_t i = 0; i < N; ++i) {
        if (!ReadFullSyncNumber(j.at(i), values[i], low, high)) return false;
    }
    return true;
}

void Anchor::PublishGohma(PlayState* play, const FullSyncGohmaState& s) {
    if (FullSyncRole(play) != FULLSYNC_OWNER) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_GOHMA_STATE");
    packet["state"] = {
        { "phase", s.phase },
        { "health", s.health },
        { "actionState", s.actionState },
        { "framesUntilNextAction", s.framesUntilNextAction },
        { "timer", s.timer },
        { "patienceTimer", s.patienceTimer },
        { "invincibilityFrames", s.invincibilityFrames },
        { "eyeClosedTimer", s.eyeClosedTimer },
        { "sfxFaintTimer", s.sfxFaintTimer },
        { "visualState", s.visualState },
        { "eyeState", s.eyeState },
        { "eyeLidBottomRotX", s.eyeLidBottomRotX },
        { "eyeLidTopRotX", s.eyeLidTopRotX },
        { "eyeIrisRotX", s.eyeIrisRotX },
        { "eyeIrisRotY", s.eyeIrisRotY },
        { "spawnGohmasActionTimer", s.spawnGohmasActionTimer },
        { "childrenGohmaState", s.childrenGohmaState },
        { "tailLimbsScaleTimers", s.tailLimbsScaleTimers },
        { "worldRot", s.worldRot },
        { "shapeRot", s.shapeRot },
        { "joints", s.joints },
        { "position", s.position },
        { "speedXZ", s.speedXZ },
        { "velocityY", s.velocityY },
        { "gravity", s.gravity },
        { "animationFrame", s.animationFrame },
        { "animationSpeed", s.animationSpeed },
        { "currentAnimFrameCount", s.currentAnimFrameCount },
        { "eyeIrisScaleX", s.eyeIrisScaleX },
        { "eyeIrisScaleY", s.eyeIrisScaleY },
        { "tailLimbsScale", s.tailLimbsScale },
        { "mainEnvColor", s.mainEnvColor },
        { "eyeEnvColor", s.eyeEnvColor },
    };
    SendJsonToRemote(packet);
}

void Anchor::HandlePacket_FullSyncGohma(const nlohmann::json& payload, bool hit) {
    if (!FullSyncScopeMatches(payload)) return;
    const auto sender = payload.at("clientId").get<uint64_t>();
    if (hit) {
        if (FullSyncRole(gPlayState) != FULLSYNC_OWNER || sender == ownClientId ||
            fullSyncGohmaHits.size() >= 16) return;
        u32 flags = 0;
        if (ReadFullSyncNumber(payload.at("flags"), flags, 1, 4294967295.0)) fullSyncGohmaHits.push(flags);
        return;
    }
    if (FullSyncRole(gPlayState) != FULLSYNC_REPLICA || sender != fullSyncSceneOwner) return;
    FullSyncGohmaState s{};
    const auto& state = payload.at("state");
    if (!ReadFullSyncNumber(state.at("phase"), s.phase, 1, 17)) return;
    if (!ReadFullSyncNumber(state.at("health"), s.health, 0, 127)) return;
    if (!ReadFullSyncNumber(state.at("actionState"), s.actionState, 0, 200)) return;
    if (!ReadFullSyncNumber(state.at("framesUntilNextAction"), s.framesUntilNextAction, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("timer"), s.timer, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("patienceTimer"), s.patienceTimer, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("invincibilityFrames"), s.invincibilityFrames, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("eyeClosedTimer"), s.eyeClosedTimer, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("sfxFaintTimer"), s.sfxFaintTimer, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("visualState"), s.visualState, 0, 5)) return;
    if (!ReadFullSyncNumber(state.at("eyeState"), s.eyeState, 0, 2)) return;
    if (!ReadFullSyncNumber(state.at("eyeLidBottomRotX"), s.eyeLidBottomRotX, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("eyeLidTopRotX"), s.eyeLidTopRotX, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("eyeIrisRotX"), s.eyeIrisRotX, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("eyeIrisRotY"), s.eyeIrisRotY, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("spawnGohmasActionTimer"), s.spawnGohmasActionTimer, 0, 1500)) return;
    if (!ReadFullSyncArray(state.at("childrenGohmaState"), s.childrenGohmaState, -1, 1)) return;
    if (!ReadFullSyncArray(state.at("tailLimbsScaleTimers"), s.tailLimbsScaleTimers, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("worldRot"), s.worldRot, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("shapeRot"), s.shapeRot, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("joints"), s.joints, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("position"), s.position, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("speedXZ"), s.speedXZ, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("velocityY"), s.velocityY, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("gravity"), s.gravity, -100, 100)) return;
    if (!ReadFullSyncNumber(state.at("animationFrame"), s.animationFrame, 0, 2000)) return;
    if (!ReadFullSyncNumber(state.at("animationSpeed"), s.animationSpeed, -20, 20)) return;
    if (!ReadFullSyncNumber(state.at("currentAnimFrameCount"), s.currentAnimFrameCount, 0, 2000)) return;
    if (!ReadFullSyncNumber(state.at("eyeIrisScaleX"), s.eyeIrisScaleX, 0, 10)) return;
    if (!ReadFullSyncNumber(state.at("eyeIrisScaleY"), s.eyeIrisScaleY, 0, 10)) return;
    if (!ReadFullSyncArray(state.at("tailLimbsScale"), s.tailLimbsScale, 0, 10)) return;
    if (!ReadFullSyncArray(state.at("mainEnvColor"), s.mainEnvColor, 0, 255)) return;
    if (!ReadFullSyncArray(state.at("eyeEnvColor"), s.eyeEnvColor, 0, 255)) return;
    fullSyncGohmaSnapshot = s;
    fullSyncGohmaAge = 0;
}

bool Anchor::ReadGohma(PlayState* play, FullSyncGohmaState& state) {
    if (FullSyncRole(play) != FULLSYNC_REPLICA || fullSyncGohmaAge > 40) return false;
    state = fullSyncGohmaSnapshot;
    return true;
}

void Anchor::SendGohmaHit(PlayState* play, u32 flags) {
    if (FullSyncRole(play) != FULLSYNC_REPLICA || fullSyncGohmaAge > 40 || !flags) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_GOHMA_HIT");
    packet["flags"] = flags;
    packet["damage"] = 0; // Owner resolves damage using its native collision rules.
    SendJsonToRemote(packet);
}

bool Anchor::PopGohmaHit(PlayState* play, u32& flags) {
    if (FullSyncRole(play) != FULLSYNC_OWNER || fullSyncGohmaHits.empty()) return false;
    flags = fullSyncGohmaHits.front();
    fullSyncGohmaHits.pop();
    return true;
}

extern "C" int FullSyncGohma_Role(PlayState* play) {
    // One real Gohma per Deku Tree boss room. Enemy randomizer requires its own adapter.
    return Anchor::Instance && play && play->sceneNum == SCENE_DEKU_TREE_BOSS &&
                   !CVarGetInteger(CVAR_ENHANCEMENT("RandomizedEnemies"), 0)
               ? Anchor::Instance->FullSyncRole(play) : FULLSYNC_LOCAL;
}
extern "C" void FullSyncGohma_Publish(PlayState* play, const FullSyncGohmaState* state) {
    if (Anchor::Instance && state) Anchor::Instance->PublishGohma(play, *state);
}
extern "C" int FullSyncGohma_Read(PlayState* play, FullSyncGohmaState* state) {
    return Anchor::Instance && state && Anchor::Instance->ReadGohma(play, *state);
}
extern "C" void FullSyncGohma_SendHit(PlayState* play, u32 flags) {
    if (Anchor::Instance) Anchor::Instance->SendGohmaHit(play, flags);
}
extern "C" int FullSyncGohma_PopHit(PlayState* play, u32* flags) {
    return Anchor::Instance && flags && Anchor::Instance->PopGohmaHit(play, *flags);
}

void Anchor::PublishLarva(PlayState* play, int child, const FullSyncLarvaState& s) {
    if (FullSyncRole(play) != FULLSYNC_OWNER || child < 0 || child >= 3) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_LARVA_STATE");
    packet["child"] = child;
    packet["state"] = {
        { "phase", s.phase },
        { "health", s.health },
        { "gomaType", s.gomaType },
        { "hatchState", s.hatchState },
        { "eggTimer", s.eggTimer },
        { "hurtTimer", s.hurtTimer },
        { "visualState", s.visualState },
        { "invincibilityTimer", s.invincibilityTimer },
        { "actionTimer", s.actionTimer },
        { "stunTimer", s.stunTimer },
        { "eyePitch", s.eyePitch },
        { "eyeYaw", s.eyeYaw },
        { "slopePitch", s.slopePitch },
        { "slopeRoll", s.slopeRoll },
        { "worldRot", s.worldRot },
        { "shapeRot", s.shapeRot },
        { "joints", s.joints },
        { "position", s.position },
        { "scale", s.scale },
        { "speedXZ", s.speedXZ },
        { "velocityY", s.velocityY },
        { "gravity", s.gravity },
        { "animationFrame", s.animationFrame },
        { "animationSpeed", s.animationSpeed },
        { "eggScale", s.eggScale },
        { "eggPitch", s.eggPitch },
        { "eggSquishAngle", s.eggSquishAngle },
        { "eggSquishAccel", s.eggSquishAccel },
        { "eggSquishAmount", s.eggSquishAmount },
        { "eggYOffset", s.eggYOffset },
        { "eyeEnvColor", s.eyeEnvColor },
        { "shieldKnockback", s.shieldKnockback },
    };
    SendJsonToRemote(packet);
}

void Anchor::HandlePacket_FullSyncLarva(const nlohmann::json& payload, bool hit) {
    if (!FullSyncScopeMatches(payload)) return;
    int child = 0;
    if (!ReadFullSyncNumber(payload.at("child"), child, 0, 2)) return;
    const auto sender = payload.at("clientId").get<uint64_t>();
    if (hit) {
        if (FullSyncRole(gPlayState) != FULLSYNC_OWNER || sender == ownClientId ||
            fullSyncLarvaHits[child].size() >= 8) return;
        u32 flags = 0;
        if (ReadFullSyncNumber(payload.at("flags"), flags, 1, 4294967295.0)) fullSyncLarvaHits[child].push(flags);
        return;
    }
    if (FullSyncRole(gPlayState) != FULLSYNC_REPLICA || sender != fullSyncSceneOwner) return;
    FullSyncLarvaState s{};
    const auto& state = payload.at("state");
    if (!ReadFullSyncNumber(state.at("phase"), s.phase, 1, 13)) return;
    if (!ReadFullSyncNumber(state.at("health"), s.health, 0, 127)) return;
    if (!ReadFullSyncNumber(state.at("gomaType"), s.gomaType, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("hatchState"), s.hatchState, 0, 3)) return;
    if (!ReadFullSyncNumber(state.at("eggTimer"), s.eggTimer, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("hurtTimer"), s.hurtTimer, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("visualState"), s.visualState, 0, 2)) return;
    if (!ReadFullSyncNumber(state.at("invincibilityTimer"), s.invincibilityTimer, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("actionTimer"), s.actionTimer, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("stunTimer"), s.stunTimer, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("eyePitch"), s.eyePitch, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("eyeYaw"), s.eyeYaw, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("slopePitch"), s.slopePitch, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("slopeRoll"), s.slopeRoll, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("worldRot"), s.worldRot, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("shapeRot"), s.shapeRot, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("joints"), s.joints, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("position"), s.position, -100000, 100000)) return;
    if (!ReadFullSyncArray(state.at("scale"), s.scale, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("speedXZ"), s.speedXZ, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("velocityY"), s.velocityY, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("gravity"), s.gravity, -100, 100)) return;
    if (!ReadFullSyncNumber(state.at("animationFrame"), s.animationFrame, 0, 2000)) return;
    if (!ReadFullSyncNumber(state.at("animationSpeed"), s.animationSpeed, -20, 20)) return;
    if (!ReadFullSyncNumber(state.at("eggScale"), s.eggScale, 0.01, 10)) return;
    if (!ReadFullSyncNumber(state.at("eggPitch"), s.eggPitch, -1000000, 1000000)) return;
    if (!ReadFullSyncNumber(state.at("eggSquishAngle"), s.eggSquishAngle, -1000000, 1000000)) return;
    if (!ReadFullSyncNumber(state.at("eggSquishAccel"), s.eggSquishAccel, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("eggSquishAmount"), s.eggSquishAmount, -10, 10)) return;
    if (!ReadFullSyncNumber(state.at("eggYOffset"), s.eggYOffset, -100000, 100000)) return;
    if (!ReadFullSyncArray(state.at("eyeEnvColor"), s.eyeEnvColor, 0, 255)) return;
    if (!ReadFullSyncArray(state.at("shieldKnockback"), s.shieldKnockback, -1000, 1000)) return;
    fullSyncLarvae[child] = s;
    fullSyncLarvaAges[child] = 0;
}

bool Anchor::ReadLarva(PlayState* play, int child, FullSyncLarvaState& s) {
    if (FullSyncRole(play) != FULLSYNC_REPLICA || child < 0 || child >= 3 ||
        fullSyncLarvaAges[child] > 40) return false;
    s = fullSyncLarvae[child];
    return true;
}

void Anchor::SendLarvaHit(PlayState* play, int child, u32 flags) {
    if (FullSyncRole(play) != FULLSYNC_REPLICA || child < 0 || child >= 3 ||
        fullSyncLarvaAges[child] > 40 || !flags) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_LARVA_HIT");
    packet["child"] = child;
    packet["flags"] = flags;
    packet["damage"] = 0;
    SendJsonToRemote(packet);
}

bool Anchor::PopLarvaHit(PlayState* play, int child, u32& flags) {
    if (FullSyncRole(play) != FULLSYNC_OWNER || child < 0 || child >= 3 ||
        fullSyncLarvaHits[child].empty()) return false;
    flags = fullSyncLarvaHits[child].front();
    fullSyncLarvaHits[child].pop();
    return true;
}

extern "C" void FullSyncLarva_Publish(PlayState* play, int child, const FullSyncLarvaState* state) {
    if (Anchor::Instance && state) Anchor::Instance->PublishLarva(play, child, *state);
}
extern "C" int FullSyncLarva_Read(PlayState* play, int child, FullSyncLarvaState* state) {
    return Anchor::Instance && state && Anchor::Instance->ReadLarva(play, child, *state);
}
extern "C" void FullSyncLarva_SendHit(PlayState* play, int child, u32 flags) {
    if (Anchor::Instance) Anchor::Instance->SendLarvaHit(play, child, flags);
}
extern "C" int FullSyncLarva_PopHit(PlayState* play, int child, u32* flags) {
    return Anchor::Instance && flags && Anchor::Instance->PopLarvaHit(play, child, *flags);
}

// Only inspect live dummy actors in the current actor list. A cached Player*
// may have been freed during scene changes or a reconnect.
Actor* Anchor::FullSyncTarget(PlayState* play, Actor* source) {
    Player* self = GET_PLAYER(play);
    Actor* best = &self->actor;
    if (FullSyncRole(play) != FULLSYNC_OWNER || !source) return best;
    const auto blocked = PLAYER_STATE1_DEAD | PLAYER_STATE1_IN_CUTSCENE |
                         PLAYER_STATE1_IN_ITEM_CS | PLAYER_STATE1_GETTING_ITEM;
    float bestDistance = (self->stateFlags1 & blocked) ? 1.0e10f : Actor_WorldDistXZToActor(source, best);
    const std::string team = CVarGetString(CVAR_REMOTE_ANCHOR("TeamId"), "default");
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_NPC].head; actor; actor = actor->next) {
        if (actor->id != ACTOR_EN_OE2 || actor->update != DummyPlayer_Update) continue;
        const auto id = GetDummyPlayerClientId(actor);
        const auto it = clients.find(id);
        if (it == clients.end()) continue;
        const auto& client = it->second;
        if (!client.online || client.self || !client.isSaveLoaded || !client.fullSync ||
            client.clientVersion != clientVersion || client.teamId != team ||
            client.seed != fullSyncSeed || client.sceneNum != play->sceneNum ||
            client.curRoomNum != play->roomCtx.curRoom.num || client.fullSyncPoseAge > 40 ||
            (client.stateFlags1 & blocked)) continue;
        const float distance = Actor_WorldDistXZToActor(source, actor);
        if (std::isfinite(distance) && distance + 15.0f < bestDistance) {
            best = actor;
            bestDistance = distance;
        }
    }
    return best;
}

extern "C" Actor* FullSyncGohma_Target(PlayState* play, Actor* source) {
    return FullSyncGohma_Role(play) == FULLSYNC_OWNER
               ? Anchor::Instance->FullSyncTarget(play, source) : &GET_PLAYER(play)->actor;
}
extern "C" f32 FullSyncGohma_TargetDistance(PlayState* play, Actor* source) {
    return Actor_WorldDistXZToActor(source, FullSyncGohma_Target(play, source));
}
