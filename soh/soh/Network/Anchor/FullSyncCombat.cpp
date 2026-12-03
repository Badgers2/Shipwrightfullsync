#include "Anchor.h"
#include <cmath>
#include <type_traits>
#include <utility>
#include "soh/ObjectExtension/ActorListIndex.h"

extern "C" {
#include "functions.h"
#include "macros.h"
#include "variables.h"
extern PlayState* gPlayState;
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
    fullSyncKeese.clear();
    fullSyncEnemies.clear();
    fullSyncDodongoAge = 1000;
    fullSyncDodongoHits = {};
    fullSyncDodongoBombs = {};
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
    if (fullSyncDodongoAge < 1000) ++fullSyncDodongoAge;
    for (auto& age : fullSyncLarvaAges) if (age < 1000) ++age;
    for (auto& [id, entry] : fullSyncKeese) {
        if (entry.age < 1000) ++entry.age;
    }
    for (auto& [id, entry] : fullSyncEnemies) if (entry.age < 1000) ++entry.age;
    if (++fullSyncPollFrames < 20) return;
    fullSyncPollFrames = 0;
    SendPacket_UpdateClientState();
    SendJsonToRemote({ { "type", "FULLSYNC_REQUEST_SCENE_AUTHORITY" }, { "quiet", true } });
    // Repeat terminal states for peers who loaded the room after an enemy died.
    if (FullSyncRole(gPlayState) == FULLSYNC_OWNER) {
        for (auto& [id, entry] : fullSyncKeese) {
            if (entry.state.phase == 11) PublishKeese(gPlayState, id, entry.state);
        }
        for (auto& [key, entry] : fullSyncEnemies) {
            if (entry.state.phase == FULLSYNC_ENEMY_REMOVED)
                PublishEnemy(gPlayState, static_cast<u32>(key), static_cast<s16>(key >> 32), entry.state);
        }
    }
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
        // Keep confirmed removals during an in-room owner handoff. Never
        // preserve hit/contact queues from the previous authority epoch.
        const bool sameEncounter = fullSyncSceneOwner && fullSyncScene == gPlayState->sceneNum &&
            fullSyncRoom == gPlayState->roomCtx.curRoom.num && fullSyncSeed == payload.at("seed").get<uint32_t>();
        auto oldEnemies = std::move(fullSyncEnemies);
        auto oldKeese = std::move(fullSyncKeese);
        ResetFullSyncCombat();
        if (sameEncounter) {
            for (auto& [key, entry] : oldEnemies) {
                if (entry.state.phase == FULLSYNC_ENEMY_REMOVED) {
                    entry.hits = {};
                    entry.contact = 0;
                    fullSyncEnemies.emplace(key, std::move(entry));
                }
            }
            for (auto& [key, entry] : oldKeese) {
                if (entry.state.phase == 11) {
                    entry.hits = {};
                    entry.contact = false;
                    fullSyncKeese.emplace(key, std::move(entry));
                }
            }
        }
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

void Anchor::PublishDodongo(PlayState* play, const FullSyncDodongoState& s) {
    if (FullSyncDodongo_Role(play) != FULLSYNC_OWNER) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_DODONGO_STATE");
    packet["state"] = {
        { "phase", s.phase },
        { "health", s.health },
        { "unk_19E", s.unk_19E },
        { "unk_1A0", s.unk_1A0 },
        { "unk_1A2", s.unk_1A2 },
        { "unk_1A4", s.unk_1A4 },
        { "unk_1A6", s.unk_1A6 },
        { "numWallCollisions", s.numWallCollisions },
        { "unk_1AA", s.unk_1AA },
        { "unk_1AC", s.unk_1AC },
        { "unk_1AE", s.unk_1AE },
        { "unk_1B0", s.unk_1B0 },
        { "playerYawInRange", s.playerYawInRange },
        { "playerPosInRange", s.playerPosInRange },
        { "unk_1BE", s.unk_1BE },
        { "unk_1C0", s.unk_1C0 },
        { "unk_1C4", s.unk_1C4 },
        { "unk_1C8", s.unk_1C8 },
        { "unk_1DA", s.unk_1DA },
        { "unk_1DC", s.unk_1DC },
        { "unk_1DE", s.unk_1DE },
        { "unk_1E0", s.unk_1E0 },
        { "unk_1E2", s.unk_1E2 },
        { "joints", s.joints },
        { "worldRot", s.worldRot },
        { "shapeRot", s.shapeRot },
        { "position", s.position },
        { "speedXZ", s.speedXZ },
        { "velocityY", s.velocityY },
        { "gravity", s.gravity },
        { "shapeYOffset", s.shapeYOffset },
        { "animationFrame", s.animationFrame },
        { "animationSpeed", s.animationSpeed },
        { "unk_1E4", s.unk_1E4 },
        { "unk_1E8", s.unk_1E8 },
        { "unk_1EC", s.unk_1EC },
        { "unk_1F8", s.unk_1F8 },
        { "unk_1FC", s.unk_1FC },
        { "unk_200", s.unk_200 },
        { "unk_204", s.unk_204 },
        { "unk_208", s.unk_208 },
        { "unk_20C", s.unk_20C },
        { "colorFilterR", s.colorFilterR },
        { "colorFilterG", s.colorFilterG },
        { "colorFilterB", s.colorFilterB },
        { "colorFilterMin", s.colorFilterMin },
        { "colorFilterMax", s.colorFilterMax },
        { "unk_224", s.unk_224 },
        { "unk_228", s.unk_228 },
        { "unk_23C", s.unk_23C },
        { "unk_240", s.unk_240 },
        { "unk_244", s.unk_244 },
        { "unk_25C", s.unk_25C },
        { "unk_324", s.unk_324 },
        { "vec", s.vec },
        { "mouthPos", s.mouthPos },
        { "firePos", s.firePos },
    };
    SendJsonToRemote(packet);
}

void Anchor::HandlePacket_FullSyncDodongo(const nlohmann::json& payload, const std::string& kind) {
    if (!FullSyncScopeMatches(payload) || !gPlayState || gPlayState->sceneNum != SCENE_DODONGOS_CAVERN_BOSS) return;
    const auto sender = payload.at("clientId").get<uint64_t>();
    if (kind == "FULLSYNC_DODONGO_HIT" || kind == "FULLSYNC_DODONGO_BOMB") {
        if (FullSyncDodongo_Role(gPlayState) != FULLSYNC_OWNER || sender == ownClientId) return;
        if (kind == "FULLSYNC_DODONGO_HIT" && fullSyncDodongoHits.size() < 16) {
            FullSyncDodongoHit hit{};
            if (ReadFullSyncNumber(payload.at("limb"), hit.limb, 0, 18) &&
                ReadFullSyncNumber(payload.at("flags"), hit.flags, 1, 4294967295.0)) {
                fullSyncDodongoHits.push(hit);
            }
        } else if (kind == "FULLSYNC_DODONGO_BOMB" && fullSyncDodongoBombs.size() < 4) {
            f32 pos[3]{};
            if (ReadFullSyncArray(payload.at("position"), pos, -100000, 100000)) {
                fullSyncDodongoBombs.push(Vec3f{pos[0], pos[1], pos[2]});
            }
        }
        return;
    }
    if (FullSyncDodongo_Role(gPlayState) != FULLSYNC_REPLICA || sender != fullSyncSceneOwner) return;
    FullSyncDodongoState s{};
    const auto& state = payload.at("state");
    if (!ReadFullSyncNumber(state.at("phase"), s.phase, 1, 10)) return;
    if (!ReadFullSyncNumber(state.at("health"), s.health, 0, 127)) return;
    if (!ReadFullSyncNumber(state.at("unk_19E"), s.unk_19E, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("unk_1A0"), s.unk_1A0, 0, 3)) return;
    if (!ReadFullSyncNumber(state.at("unk_1A2"), s.unk_1A2, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("unk_1A4"), s.unk_1A4, 0, 3000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1A6"), s.unk_1A6, 0, 3000)) return;
    if (!ReadFullSyncNumber(state.at("numWallCollisions"), s.numWallCollisions, 0, 10)) return;
    if (!ReadFullSyncNumber(state.at("unk_1AA"), s.unk_1AA, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("unk_1AC"), s.unk_1AC, 0, 1500)) return;
    if (!ReadFullSyncNumber(state.at("unk_1AE"), s.unk_1AE, 0, 50)) return;
    if (!ReadFullSyncNumber(state.at("unk_1B0"), s.unk_1B0, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("playerYawInRange"), s.playerYawInRange, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("playerPosInRange"), s.playerPosInRange, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("unk_1BE"), s.unk_1BE, 0, 2000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1C0"), s.unk_1C0, 0, 2000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1C4"), s.unk_1C4, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("unk_1C8"), s.unk_1C8, 0, 2000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1DA"), s.unk_1DA, 0, 2000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1DC"), s.unk_1DC, 0, 2000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1DE"), s.unk_1DE, 0, 2000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1E0"), s.unk_1E0, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("unk_1E2"), s.unk_1E2, 0, 1)) return;
    if (!ReadFullSyncArray(state.at("joints"), s.joints, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("worldRot"), s.worldRot, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("shapeRot"), s.shapeRot, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("position"), s.position, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("speedXZ"), s.speedXZ, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("velocityY"), s.velocityY, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("gravity"), s.gravity, -100, 100)) return;
    if (!ReadFullSyncNumber(state.at("shapeYOffset"), s.shapeYOffset, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("animationFrame"), s.animationFrame, -2000, 2000)) return;
    if (!ReadFullSyncNumber(state.at("animationSpeed"), s.animationSpeed, -20, 20)) return;
    if (!ReadFullSyncNumber(state.at("unk_1E4"), s.unk_1E4, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1E8"), s.unk_1E8, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1EC"), s.unk_1EC, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1F8"), s.unk_1F8, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_1FC"), s.unk_1FC, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_200"), s.unk_200, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_204"), s.unk_204, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_208"), s.unk_208, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_20C"), s.unk_20C, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("colorFilterR"), s.colorFilterR, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("colorFilterG"), s.colorFilterG, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("colorFilterB"), s.colorFilterB, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("colorFilterMin"), s.colorFilterMin, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("colorFilterMax"), s.colorFilterMax, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_224"), s.unk_224, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_228"), s.unk_228, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_23C"), s.unk_23C, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_240"), s.unk_240, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("unk_244"), s.unk_244, -100000, 100000)) return;
    if (!ReadFullSyncArray(state.at("unk_25C"), s.unk_25C, -10000000, 10000000)) return;
    if (!ReadFullSyncArray(state.at("unk_324"), s.unk_324, -100, 100)) return;
    if (!ReadFullSyncArray(state.at("vec"), s.vec, -100000, 100000)) return;
    if (!ReadFullSyncArray(state.at("mouthPos"), s.mouthPos, -100000, 100000)) return;
    if (!ReadFullSyncArray(state.at("firePos"), s.firePos, -100000, 100000)) return;
    fullSyncDodongoSnapshot = s;
    fullSyncDodongoAge = 0;
}

bool Anchor::ReadDodongo(PlayState* play, FullSyncDodongoState& s) {
    if (FullSyncDodongo_Role(play) != FULLSYNC_REPLICA || fullSyncDodongoAge > 40) return false;
    s = fullSyncDodongoSnapshot;
    return true;
}

void Anchor::SendDodongoHit(PlayState* play, int limb, u32 flags) {
    if (FullSyncDodongo_Role(play) != FULLSYNC_REPLICA || fullSyncDodongoAge > 40 ||
        limb < 0 || limb >= 19 || !flags) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_DODONGO_HIT");
    packet["limb"] = limb;
    packet["flags"] = flags;
    packet["damage"] = 0;
    SendJsonToRemote(packet);
}

bool Anchor::PopDodongoHit(PlayState* play, FullSyncDodongoHit& hit) {
    if (FullSyncDodongo_Role(play) != FULLSYNC_OWNER || fullSyncDodongoHits.empty()) return false;
    hit = fullSyncDodongoHits.front();
    fullSyncDodongoHits.pop();
    return true;
}

void Anchor::SendDodongoBomb(PlayState* play, const Vec3f& position) {
    if (FullSyncDodongo_Role(play) != FULLSYNC_REPLICA || fullSyncDodongoAge > 40) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_DODONGO_BOMB");
    packet["position"] = { position.x, position.y, position.z };
    SendJsonToRemote(packet);
}

bool Anchor::PopDodongoBomb(PlayState* play, Vec3f& position) {
    if (FullSyncDodongo_Role(play) != FULLSYNC_OWNER || fullSyncDodongoBombs.empty()) return false;
    position = fullSyncDodongoBombs.front();
    fullSyncDodongoBombs.pop();
    return true;
}

extern "C" int FullSyncDodongo_Role(PlayState* play) {
    return Anchor::Instance && play && play->sceneNum == SCENE_DODONGOS_CAVERN_BOSS &&
                   !CVarGetInteger(CVAR_ENHANCEMENT("RandomizedEnemies"), 0)
               ? Anchor::Instance->FullSyncRole(play) : FULLSYNC_LOCAL;
}
extern "C" Actor* FullSyncDodongo_Target(PlayState* play, Actor* source) {
    return FullSyncDodongo_Role(play) == FULLSYNC_OWNER
               ? Anchor::Instance->FullSyncTarget(play, source) : &GET_PLAYER(play)->actor;
}
extern "C" void FullSyncDodongo_Publish(PlayState* play, const FullSyncDodongoState* state) {
    if (Anchor::Instance && state) Anchor::Instance->PublishDodongo(play, *state);
}
extern "C" int FullSyncDodongo_Read(PlayState* play, FullSyncDodongoState* state) {
    return Anchor::Instance && state && Anchor::Instance->ReadDodongo(play, *state);
}
extern "C" void FullSyncDodongo_SendHit(PlayState* play, int limb, u32 flags) {
    if (Anchor::Instance) Anchor::Instance->SendDodongoHit(play, limb, flags);
}
extern "C" int FullSyncDodongo_PopHit(PlayState* play, FullSyncDodongoHit* hit) {
    return Anchor::Instance && hit && Anchor::Instance->PopDodongoHit(play, *hit);
}
extern "C" void FullSyncDodongo_SendBomb(PlayState* play, const Vec3f* position) {
    if (Anchor::Instance && position) Anchor::Instance->SendDodongoBomb(play, *position);
}
extern "C" int FullSyncDodongo_PopBomb(PlayState* play, Vec3f* position) {
    return Anchor::Instance && position && Anchor::Instance->PopDodongoBomb(play, *position);
}

extern "C" u32 FullSyncMapActor_Id(PlayState* play, Actor* actor) {
    if (!play || !actor || actor->room < 0 || actor->room != play->roomCtx.curRoom.num) return 0;
    const s16 index = GetActorListIndex(actor);
    if (index < 0 || gSaveContext.sceneLayer < 0 || gSaveContext.sceneLayer > 255) return 0;
    return 1 + (static_cast<u32>(gSaveContext.sceneLayer) << 16) + static_cast<u16>(index);
}

extern "C" int FullSyncKeese_Role(PlayState* play, Actor* actor) {
    return Anchor::Instance && FullSyncMapActor_Id(play, actor) &&
           !CVarGetInteger(CVAR_ENHANCEMENT("RandomizedEnemies"), 0)
        ? Anchor::Instance->FullSyncRole(play) : FULLSYNC_LOCAL;
}

extern "C" Actor* FullSyncKeese_Target(PlayState* play, Actor* actor) {
    return FullSyncKeese_Role(play, actor) == FULLSYNC_OWNER
        ? Anchor::Instance->FullSyncTarget(play, actor) : &GET_PLAYER(play)->actor;
}

void Anchor::PublishKeese(PlayState* play, u32 id, const FullSyncKeeseState& s) {
    if (FullSyncRole(play) != FULLSYNC_OWNER || !id) return;
    if (s.phase == 11 && (fullSyncKeese.contains(id) || fullSyncKeese.size() < 512)) {
        auto& entry = fullSyncKeese[id];
        entry.state = s;
        entry.age = 0;
        entry.hits = {};
        entry.contact = false;
    }
    auto packet = MakeFullSyncPacket("FULLSYNC_KEESE_STATE");
    packet["actor"] = id;
    packet["state"] = {
        { "phase", s.phase },
        { "health", s.health },
        { "params", s.params },
        { "auraType", s.auraType },
        { "onFire", s.onFire },
        { "timer", s.timer },
        { "targetPitch", s.targetPitch },
        { "colorFilterParams", s.colorFilterParams },
        { "colorFilterTimer", s.colorFilterTimer },
        { "naviEnemyId", s.naviEnemyId },
        { "touchEffect", s.touchEffect },
        { "attention", s.attention },
        { "worldRot", s.worldRot },
        { "shapeRot", s.shapeRot },
        { "joints", s.joints },
        { "position", s.position },
        { "scale", s.scale },
        { "speedXZ", s.speedXZ },
        { "velocityY", s.velocityY },
        { "gravity", s.gravity },
        { "maxAltitude", s.maxAltitude },
        { "animationFrame", s.animationFrame },
        { "animationSpeed", s.animationSpeed },
    };
    SendJsonToRemote(packet);
}

void Anchor::HandlePacket_FullSyncKeese(const nlohmann::json& payload, const std::string& kind) {
    if (!FullSyncScopeMatches(payload)) return;
    u32 id = 0;
    if (!ReadFullSyncNumber(payload.at("actor"), id, 1, 16777216)) return;
    const auto sender = payload.at("clientId").get<uint64_t>();
    if (!fullSyncKeese.contains(id) && fullSyncKeese.size() >= 512) return;
    if (kind == "FULLSYNC_KEESE_HIT" || kind == "FULLSYNC_KEESE_CONTACT") {
        if (FullSyncRole(gPlayState) != FULLSYNC_OWNER || sender == ownClientId) return;
        auto& entry = fullSyncKeese[id];
        if (entry.state.phase == 11) return;
        if (kind == "FULLSYNC_KEESE_CONTACT") {
            entry.contact = true;
            return;
        }
        u32 flags = 0;
        if (entry.hits.size() < 2 && ReadFullSyncNumber(payload.at("flags"), flags, 1, 4294967295.0)) {
            entry.hits.push(flags);
        }
        return;
    }
    if (FullSyncRole(gPlayState) != FULLSYNC_REPLICA || sender != fullSyncSceneOwner) return;
    FullSyncKeeseState s{};
    const auto& state = payload.at("state");
    if (!ReadFullSyncNumber(state.at("phase"), s.phase, 1, 11)) return;
    if (!ReadFullSyncNumber(state.at("health"), s.health, 0, 127)) return;
    if (!ReadFullSyncNumber(state.at("params"), s.params, 0, 4)) return;
    if (!ReadFullSyncNumber(state.at("auraType"), s.auraType, 0, 2)) return;
    if (!ReadFullSyncNumber(state.at("onFire"), s.onFire, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("timer"), s.timer, 0, 1000)) return;
    if (!ReadFullSyncNumber(state.at("targetPitch"), s.targetPitch, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("colorFilterParams"), s.colorFilterParams, 0, 65535)) return;
    if (!ReadFullSyncNumber(state.at("colorFilterTimer"), s.colorFilterTimer, 0, 255)) return;
    if (!ReadFullSyncNumber(state.at("naviEnemyId"), s.naviEnemyId, 0, 255)) return;
    if (!ReadFullSyncNumber(state.at("touchEffect"), s.touchEffect, 0, 2)) return;
    if (!ReadFullSyncNumber(state.at("attention"), s.attention, 0, 1)) return;
    if (!ReadFullSyncArray(state.at("worldRot"), s.worldRot, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("shapeRot"), s.shapeRot, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("joints"), s.joints, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("position"), s.position, -100000, 100000)) return;
    if (!ReadFullSyncArray(state.at("scale"), s.scale, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("speedXZ"), s.speedXZ, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("velocityY"), s.velocityY, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("gravity"), s.gravity, -100, 100)) return;
    if (!ReadFullSyncNumber(state.at("maxAltitude"), s.maxAltitude, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("animationFrame"), s.animationFrame, 0, 2000)) return;
    if (!ReadFullSyncNumber(state.at("animationSpeed"), s.animationSpeed, -20, 20)) return;
    auto& entry = fullSyncKeese[id];
    if (entry.state.phase == 11 && s.phase != 11) return;
    entry.state = s;
    entry.age = 0;
}

bool Anchor::ReadKeese(PlayState* play, u32 id, FullSyncKeeseState& state) {
    if (FullSyncRole(play) != FULLSYNC_REPLICA || !fullSyncKeese.contains(id)) return false;
    const auto& entry = fullSyncKeese.at(id);
    if (entry.age > 40 && entry.state.phase != 11) return false;
    state = entry.state;
    return true;
}

void Anchor::SendKeeseHit(PlayState* play, u32 id, u32 flags) {
    if (FullSyncRole(play) != FULLSYNC_REPLICA || !id || !flags) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_KEESE_HIT");
    packet["actor"] = id;
    packet["flags"] = flags;
    packet["damage"] = 0;
    SendJsonToRemote(packet);
}

bool Anchor::PopKeeseHit(PlayState* play, u32 id, u32& flags) {
    if (FullSyncRole(play) != FULLSYNC_OWNER || !fullSyncKeese.contains(id)) return false;
    auto& hits = fullSyncKeese.at(id).hits;
    if (hits.empty()) return false;
    flags = hits.front();
    hits.pop();
    return true;
}

void Anchor::SendKeeseContact(PlayState* play, u32 id) {
    if (FullSyncRole(play) != FULLSYNC_REPLICA || !id) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_KEESE_CONTACT");
    packet["actor"] = id;
    SendJsonToRemote(packet);
}

bool Anchor::PopKeeseContact(PlayState* play, u32 id) {
    if (FullSyncRole(play) != FULLSYNC_OWNER || !fullSyncKeese.contains(id)) return false;
    auto& entry = fullSyncKeese.at(id);
    bool contact = entry.contact;
    entry.contact = false;
    return contact;
}

extern "C" void FullSyncKeese_Publish(PlayState* play, Actor* actor, const FullSyncKeeseState* s) {
    if (s && FullSyncKeese_Role(play, actor) == FULLSYNC_OWNER)
        Anchor::Instance->PublishKeese(play, FullSyncMapActor_Id(play, actor), *s);
}
extern "C" int FullSyncKeese_Read(PlayState* play, Actor* actor, FullSyncKeeseState* s) {
    return s && FullSyncKeese_Role(play, actor) == FULLSYNC_REPLICA &&
           Anchor::Instance->ReadKeese(play, FullSyncMapActor_Id(play, actor), *s);
}
extern "C" void FullSyncKeese_SendHit(PlayState* play, Actor* actor, u32 flags) {
    if (FullSyncKeese_Role(play, actor) == FULLSYNC_REPLICA)
        Anchor::Instance->SendKeeseHit(play, FullSyncMapActor_Id(play, actor), flags);
}
extern "C" int FullSyncKeese_PopHit(PlayState* play, Actor* actor, u32* flags) {
    return flags && FullSyncKeese_Role(play, actor) == FULLSYNC_OWNER &&
           Anchor::Instance->PopKeeseHit(play, FullSyncMapActor_Id(play, actor), *flags);
}
extern "C" void FullSyncKeese_SendContact(PlayState* play, Actor* actor) {
    if (FullSyncKeese_Role(play, actor) == FULLSYNC_REPLICA)
        Anchor::Instance->SendKeeseContact(play, FullSyncMapActor_Id(play, actor));
}
extern "C" int FullSyncKeese_PopContact(PlayState* play, Actor* actor) {
    return FullSyncKeese_Role(play, actor) == FULLSYNC_OWNER &&
           Anchor::Instance->PopKeeseContact(play, FullSyncMapActor_Id(play, actor));
}

static bool FullSyncEnemyType(s16 type) {
    return type == ACTOR_EN_TITE || type == ACTOR_EN_DEKUBABA || type == ACTOR_EN_CROW ||
           type == ACTOR_EN_BILI || type == ACTOR_EN_WF || type == ACTOR_EN_ST || type == ACTOR_EN_SKB || type == ACTOR_EN_TEST || type == ACTOR_EN_DODONGO;
}
static uint64_t FullSyncEnemyKey(u32 id, s16 type) {
    return (static_cast<uint64_t>(static_cast<u16>(type)) << 32) | id;
}

void Anchor::PublishEnemy(PlayState* play, u32 id, s16 type, const FullSyncEnemyState& s) {
    if (FullSyncRole(play) != FULLSYNC_OWNER || !id || !FullSyncEnemyType(type)) return;
    const auto key = FullSyncEnemyKey(id, type);
    if (fullSyncEnemies.contains(key) || fullSyncEnemies.size() < 512) {
        auto& entry = fullSyncEnemies[key];
        entry.state = s;
        entry.age = 0;
        if (s.phase == FULLSYNC_ENEMY_REMOVED) {
            entry.hits = {};
            entry.bombs = {};
            entry.contact = 0;
        }
    }
    auto packet = MakeFullSyncPacket("FULLSYNC_ENEMY_STATE");
    packet["actor"] = id;
    packet["actorType"] = type;
    packet["state"] = {
        { "phase", s.phase },
        { "health", s.health },
        { "params", s.params },
        { "animation", s.animation },
        { "mode", s.mode },
        { "limbCount", s.limbCount },
        { "elementCount", s.elementCount },
        { "at", s.at },
        { "ac", s.ac },
        { "oc", s.oc },
        { "hard", s.hard },
        { "baseEnabled", s.baseEnabled },
        { "colType", s.colType },
        { "attention", s.attention },
        { "hostile", s.hostile },
        { "drawUnculled", s.drawUnculled },
        { "colorTimer", s.colorTimer },
        { "colorParams", s.colorParams },
        { "dropFlag", s.dropFlag },
        { "bumpMask", s.bumpMask },
        { "touchMask", s.touchMask },
        { "ocMask", s.ocMask },
        { "worldRot", s.worldRot },
        { "shapeRot", s.shapeRot },
        { "joints", s.joints },
        { "polygonFlags", s.polygonFlags },
        { "spheres", s.spheres },
        { "custom", s.custom },
        { "position", s.position },
        { "focus", s.focus },
        { "scale", s.scale },
        { "velocity", s.velocity },
        { "speed", s.speed },
        { "gravity", s.gravity },
        { "yOffset", s.yOffset },
        { "startFrame", s.startFrame },
        { "endFrame", s.endFrame },
        { "frame", s.frame },
        { "playSpeed", s.playSpeed },
        { "customFloat", s.customFloat },
    };
    if (type == ACTOR_EN_BILI || type == ACTOR_EN_WF || type == ACTOR_EN_ST || type == ACTOR_EN_TEST)
        packet["state"]["cylinders"] = s.cylinders;
    if (type == ACTOR_EN_TEST) packet["state"]["upperJoints"] = s.upperJoints;
    if (type == ACTOR_EN_TEST || type == ACTOR_EN_DODONGO)
        packet["state"]["polygonVertices"] = s.polygonVertices;
    if (type == ACTOR_EN_DODONGO) {
        packet["state"]["bombSender"] = s.bombSender;
        packet["state"]["bombRequest"] = s.bombRequest;
    }
    SendJsonToRemote(packet);
}

void Anchor::HandlePacket_FullSyncEnemy(const nlohmann::json& payload, const std::string& kind) {
    if (!FullSyncScopeMatches(payload)) return;
    u32 id = 0;
    s16 type = 0;
    if (!ReadFullSyncNumber(payload.at("actor"), id, 1, 16777216) ||
        !ReadFullSyncNumber(payload.at("actorType"), type, 0, 511) || !FullSyncEnemyType(type)) return;
    const auto sender = payload.at("clientId").get<uint64_t>();
    const auto key = FullSyncEnemyKey(id, type);
    if (!fullSyncEnemies.contains(key) && fullSyncEnemies.size() >= 512) return;
    if (kind == "FULLSYNC_ENEMY_HIT" || kind == "FULLSYNC_ENEMY_CONTACT" || kind == "FULLSYNC_ENEMY_BOMB") {
        if (FullSyncRole(gPlayState) != FULLSYNC_OWNER || sender == ownClientId) return;
        // Unknown or inactive actor slots cannot create hit queues.
        if (!fullSyncEnemies.contains(key)) return;
        auto& entry = fullSyncEnemies.at(key);
        if (entry.age > 40 || entry.state.phase == FULLSYNC_ENEMY_REMOVED) return;
        if (kind == "FULLSYNC_ENEMY_CONTACT") {
            const bool skullContact = type == ACTOR_EN_ST &&
                ((entry.state.cylinders[36] | entry.state.cylinders[48] | entry.state.cylinders[60]) & 4);
            if ((entry.state.at || skullContact || (entry.state.polygonFlags & 1)) && payload.at("bounced").is_boolean())
                entry.contact = payload.at("bounced").get<bool>() ? 2 : 1;
            return;
        }
        if (entry.state.health == 0) return;
        if (kind == "FULLSYNC_ENEMY_BOMB") {
            f32 p[3]{};
            u32 request = 0, senderId = 0;
            if (type == ACTOR_EN_DODONGO && entry.state.custom[0] >= 4 && entry.bombs.size() < 2 &&
                ReadFullSyncNumber(payload.at("request"), request, 1, 4294967295.0) &&
                ReadFullSyncNumber(payload.at("clientId"), senderId, 1, 4294967295.0) &&
                ReadFullSyncArray(payload.at("position"), p, -100000, 100000) &&
                !(entry.state.bombSender == senderId && entry.state.bombRequest == request)) {
                entry.bombs.push(FullSyncEnemyBomb{Vec3f{p[0], p[1], p[2]}, senderId, request});
            }
            return;
        }
        FullSyncEnemyHit hit{};
        if (entry.hits.size() < 2 &&
            ReadFullSyncNumber(payload.at("element"), hit.element, 0, 8) &&
            ReadFullSyncNumber(payload.at("flags"), hit.flags, 1, 4294967295.0)) {
            bool enabled = entry.state.ac && hit.element < entry.state.elementCount &&
                           (entry.state.bumpMask & (1u << hit.element));
            if (type == ACTOR_EN_BILI && hit.element == 0)
                enabled = (entry.state.cylinders[0] & 2) && (entry.state.cylinders[3] & 1);
            if (type == ACTOR_EN_WF && (hit.element == 4 || hit.element == 5)) {
                const int offset = (hit.element - 4) * 12;
                enabled = (entry.state.cylinders[offset] & 2) && (entry.state.cylinders[offset + 3] & 1);
            }
            // Skulltula chooses its front/back AC surface per local player.
            // The authority may face a different player, so accept either
            // side while the native AC window is open.
            if (type == ACTOR_EN_ST && hit.element >= 0 && hit.element <= 2) {
                const int offset = hit.element * 12;
                enabled = ((entry.state.cylinders[0] | entry.state.cylinders[12] |
                            entry.state.cylinders[24]) & 2) && (entry.state.cylinders[offset + 3] & 1);
            }
            if (type == ACTOR_EN_TEST && hit.element <= 1) {
                const int offset = hit.element * 12;
                enabled = (entry.state.cylinders[offset] & 2) && (entry.state.cylinders[offset + 3] & 1);
            }
            if (type == ACTOR_EN_DODONGO && hit.element >= 6 && hit.element <= 8)
                enabled = (entry.state.polygonFlags & 2) != 0;
            if (enabled) entry.hits.push(hit);
        }
        return;
    }
    if (FullSyncRole(gPlayState) != FULLSYNC_REPLICA || sender != fullSyncSceneOwner) return;
    FullSyncEnemyState s{};
    const auto& state = payload.at("state");
    if (!ReadFullSyncNumber(state.at("phase"), s.phase, 1, 255)) return;
    if (!ReadFullSyncNumber(state.at("health"), s.health, 0, 255)) return;
    if (!ReadFullSyncNumber(state.at("params"), s.params, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("animation"), s.animation, 0, 31)) return;
    if (!ReadFullSyncNumber(state.at("mode"), s.mode, 0, 5)) return;
    if (!ReadFullSyncNumber(state.at("limbCount"), s.limbCount, 1, 64)) return;
    if (!ReadFullSyncNumber(state.at("elementCount"), s.elementCount, 1, 8)) return;
    if (!ReadFullSyncNumber(state.at("at"), s.at, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("ac"), s.ac, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("oc"), s.oc, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("hard"), s.hard, 0, 1)) return;
    if (!state.contains("baseEnabled")) s.baseEnabled = 7;
    else if (!ReadFullSyncNumber(state.at("baseEnabled"), s.baseEnabled, 0, 7)) return;
    if (!ReadFullSyncNumber(state.at("colType"), s.colType, 0, 13)) return;
    if (!ReadFullSyncNumber(state.at("attention"), s.attention, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("hostile"), s.hostile, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("drawUnculled"), s.drawUnculled, 0, 1)) return;
    if (!ReadFullSyncNumber(state.at("colorTimer"), s.colorTimer, 0, 255)) return;
    if (!ReadFullSyncNumber(state.at("colorParams"), s.colorParams, 0, 65535)) return;
    if (!ReadFullSyncNumber(state.at("dropFlag"), s.dropFlag, 0, 255)) return;
    if (!ReadFullSyncNumber(state.at("bumpMask"), s.bumpMask, 0, 255)) return;
    if (!ReadFullSyncNumber(state.at("touchMask"), s.touchMask, 0, 255)) return;
    if (!ReadFullSyncNumber(state.at("ocMask"), s.ocMask, 0, 255)) return;
    if (!ReadFullSyncArray(state.at("worldRot"), s.worldRot, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("shapeRot"), s.shapeRot, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("joints"), s.joints, -32768, 32767)) return;
    if (type == ACTOR_EN_TEST && !ReadFullSyncArray(state.at("upperJoints"), s.upperJoints, -32768, 32767)) return;
    if (!ReadFullSyncNumber(state.at("polygonFlags"), s.polygonFlags, 0, 3)) return;
    if ((type == ACTOR_EN_TEST || type == ACTOR_EN_DODONGO) &&
        !ReadFullSyncArray(state.at("polygonVertices"), s.polygonVertices, -100000, 100000)) return;
    if (type == ACTOR_EN_DODONGO &&
        (!ReadFullSyncNumber(state.at("bombSender"), s.bombSender, 0, 4294967295.0) ||
         !ReadFullSyncNumber(state.at("bombRequest"), s.bombRequest, 0, 4294967295.0))) return;
    if (!ReadFullSyncArray(state.at("spheres"), s.spheres, -32768, 32767)) return;
    if ((type == ACTOR_EN_BILI || type == ACTOR_EN_WF || type == ACTOR_EN_ST || type == ACTOR_EN_TEST) && !state.contains("cylinders")) return;
    if (state.contains("cylinders") && !ReadFullSyncArray(state.at("cylinders"), s.cylinders, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("custom"), s.custom, -32768, 32767)) return;
    if (!ReadFullSyncArray(state.at("position"), s.position, -100000, 100000)) return;
    if (!ReadFullSyncArray(state.at("focus"), s.focus, -100000, 100000)) return;
    if (!ReadFullSyncArray(state.at("scale"), s.scale, 0, 10)) return;
    if (!ReadFullSyncArray(state.at("velocity"), s.velocity, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("speed"), s.speed, -1000, 1000)) return;
    if (!ReadFullSyncNumber(state.at("gravity"), s.gravity, -100, 100)) return;
    if (!ReadFullSyncNumber(state.at("yOffset"), s.yOffset, -100000, 100000)) return;
    if (!ReadFullSyncNumber(state.at("startFrame"), s.startFrame, -1, 2000)) return;
    if (!ReadFullSyncNumber(state.at("endFrame"), s.endFrame, -1, 2000)) return;
    if (!ReadFullSyncNumber(state.at("frame"), s.frame, -1, 2000)) return;
    if (!ReadFullSyncNumber(state.at("playSpeed"), s.playSpeed, -20, 20)) return;
    if (!ReadFullSyncArray(state.at("customFloat"), s.customFloat, -100000, 100000)) return;
    // Actor adapters impose tighter phase/animation/limb/element bounds.
    if (s.phase != FULLSYNC_ENEMY_REMOVED &&
        ((type == ACTOR_EN_TITE && (s.phase > 10 || s.animation > 5 || s.limbCount != 25 || s.elementCount != 1 ||
             s.custom[0] < 0 || s.custom[0] > 12 || s.custom[1] < 0 || s.custom[1] > 2 ||
             s.custom[3] < 0 || s.custom[3] > 255 || s.custom[4] < 0 || s.custom[4] > 15 ||
             s.custom[5] < 0 || s.custom[5] > 48 || s.custom[6] < 0 || s.custom[6] > 127)) ||
         (type == ACTOR_EN_DEKUBABA && (s.phase > 14 || s.animation > 1 || s.limbCount != 8 || s.elementCount != 7 ||
             s.custom[0] < 0 || s.custom[0] > 1000 || s.customFloat[0] < 0 || s.customFloat[0] > 1000)) ||
         (type == ACTOR_EN_CROW && (s.phase > 6 || s.animation != 0 || s.limbCount != 9 || s.elementCount != 1 ||
             s.params < 0 || s.params > 1 || s.custom[0] < 0 || s.custom[0] > 1000 ||
             s.custom[3] < 0 || s.custom[3] > 10 || s.custom[4] < 0 || s.custom[4] > 1 ||
             s.customFloat[0] < 0 || s.customFloat[0] > 10000)) ||
         (type == ACTOR_EN_BILI && (s.phase > 11 || s.animation > 2 || s.limbCount != 5 || s.elementCount != 1 ||
             (s.params != -1 && s.params != 1) || s.custom[0] < 0 || s.custom[0] > 1000 ||
             s.custom[1] < 0 || s.custom[1] > 7 || s.custom[2] < 0 || s.custom[2] > 1 ||
             s.custom[3] < 0 || s.custom[3] > 1)) ||
         (type == ACTOR_EN_WF && (s.phase > 14 || s.animation > 7 || s.limbCount != 22 || s.elementCount != 4 ||
             s.params < 0 || s.params > 1 || s.custom[0] < 0 || s.custom[0] > 15 ||
             s.custom[1] < 0 || s.custom[1] > 1000 || s.custom[2] < -1 || s.custom[2] > 1 ||
             s.custom[3] < 0 || s.custom[3] > 3 || s.custom[4] < 0 || s.custom[4] > 40 ||
             s.custom[5] < 0 || s.custom[5] > 15)) ||
         (type == ACTOR_EN_ST && (s.phase > 9 || s.animation > 2 || s.limbCount != 30 || s.elementCount != 1 ||
             s.custom[15] < 0 || s.custom[15] > 1 || s.custom[16] < 0 || s.custom[16] > 255 ||
             s.custom[17] < 0 || s.custom[17] > 255 || s.custom[18] < 0 || s.custom[18] > 255)) ||
         (type == ACTOR_EN_SKB && (s.phase > 8 || s.animation > 4 || s.limbCount != 20 || s.elementCount != 2 ||
             s.custom[0] < 0 || s.custom[0] > 6 || s.custom[1] < 0 || s.custom[1] > 1 ||
             s.custom[2] < 0 || s.custom[2] > 15 || s.custom[3] < 0 || s.custom[3] > 15 ||
             s.customFloat[0] < 0 || s.customFloat[0] > 1000)) ||
         (type == ACTOR_EN_TEST && (s.phase > 25 || s.animation > 15 || s.limbCount != 61 || s.elementCount != 1 ||
             s.params < 0 || s.params > 3 || s.custom[0] < 0 || s.custom[0] > 24 ||
             s.custom[1] < 0 || s.custom[1] > 5 || s.custom[2] < -1 || s.custom[2] > 1 ||
             s.custom[3] < 0 || s.custom[3] > 40 || s.custom[4] < 0 || s.custom[4] > 15 ||
             s.custom[5] < 0 || s.custom[5] > 255 || s.custom[14] < 0 || s.custom[14] > 15 ||
             s.customFloat[3] < 0 || s.customFloat[3] > 4)) ||
         (type == ACTOR_EN_DODONGO && (s.phase > 8 || s.animation > 7 || s.limbCount != 31 || s.elementCount != 6 ||
             s.custom[0] < 0 || s.custom[0] > 8 || s.custom[3] < 0 || s.custom[3] > 36 ||
             s.custom[5] < 0 || s.custom[5] > 15 || s.custom[6] < 0 || s.custom[6] > 1 ||
             s.custom[7] < 0 || s.custom[7] > 15 || s.customFloat[0] < 0 || s.customFloat[0] > 3 ||
             s.customFloat[1] < 0 || s.customFloat[1] > 3 || s.customFloat[2] < 0 || s.customFloat[2] > 3)))) return;
    for (int slot = 0; slot < 6; ++slot) {
        const s16* cy = &s.cylinders[slot * 12];
        if (cy[0] < 0 || cy[0] > 7 || cy[1] < 0 || cy[1] > 15 || cy[2] < 0 || cy[2] > 13 ||
            cy[3] < 0 || cy[3] > 7 || cy[4] < 0 || cy[4] > 255 || cy[5] < 0 || cy[5] > 255 ||
            cy[9] < 0 || cy[9] > 2000 || cy[10] < 0 || cy[10] > 2000) return;
    }
    for (int i = 0; i < s.elementCount; ++i) {
        if (s.spheres[i * 4 + 3] < 0 || s.spheres[i * 4 + 3] > 2000) return;
    }
    auto& entry = fullSyncEnemies[key];
    if (entry.state.phase == FULLSYNC_ENEMY_REMOVED && s.phase != FULLSYNC_ENEMY_REMOVED) return;
    entry.state = s;
    entry.age = 0;
}

bool Anchor::ReadEnemy(PlayState* play, u32 id, s16 type, FullSyncEnemyState& state) {
    const auto key = FullSyncEnemyKey(id, type);
    if (FullSyncRole(play) != FULLSYNC_REPLICA || !fullSyncEnemies.contains(key)) return false;
    const auto& entry = fullSyncEnemies.at(key);
    if (entry.age > 40 && entry.state.phase != FULLSYNC_ENEMY_REMOVED) return false;
    state = entry.state;
    return true;
}

void Anchor::SendEnemyHit(PlayState* play, u32 id, s16 type, int element, u32 flags) {
    if (FullSyncRole(play) != FULLSYNC_REPLICA || !id || !flags || element < 0 || element >= 9) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_ENEMY_HIT");
    packet["actor"] = id;
    packet["actorType"] = type;
    packet["element"] = element;
    packet["flags"] = flags;
    packet["damage"] = 0; // Authority derives damage/effect from its native table.
    SendJsonToRemote(packet);
}
bool Anchor::PopEnemyHit(PlayState* play, u32 id, s16 type, FullSyncEnemyHit& hit) {
    const auto key = FullSyncEnemyKey(id, type);
    if (FullSyncRole(play) != FULLSYNC_OWNER || !fullSyncEnemies.contains(key)) return false;
    auto& entry = fullSyncEnemies.at(key);
    if (entry.hits.empty()) return false;
    hit = entry.hits.front();
    entry.hits.pop();
    return true;
}
void Anchor::SendEnemyContact(PlayState* play, u32 id, s16 type, bool bounced) {
    if (FullSyncRole(play) != FULLSYNC_REPLICA || !id) return;
    auto packet = MakeFullSyncPacket("FULLSYNC_ENEMY_CONTACT");
    packet["actor"] = id;
    packet["actorType"] = type;
    packet["bounced"] = bounced;
    SendJsonToRemote(packet);
}
int Anchor::PopEnemyContact(PlayState* play, u32 id, s16 type) {
    const auto key = FullSyncEnemyKey(id, type);
    if (FullSyncRole(play) != FULLSYNC_OWNER || !fullSyncEnemies.contains(key)) return 0;
    auto& entry = fullSyncEnemies.at(key);
    int contact = entry.contact;
    entry.contact = 0;
    return contact;
}

extern "C" int FullSyncEnemy_Role(PlayState* play, Actor* actor) {
    return Anchor::Instance && actor && FullSyncEnemyType(actor->id) &&
           (actor->id != ACTOR_EN_BILI || actor->params == -1 || actor->params == 1) &&
           (actor->id != ACTOR_EN_TEST || (actor->params >= 0 && actor->params <= 3)) &&
           FullSyncMapActor_Id(play, actor) &&
           !CVarGetInteger(CVAR_ENHANCEMENT("RandomizedEnemies"), 0)
        ? Anchor::Instance->FullSyncRole(play) : FULLSYNC_LOCAL;
}
extern "C" Actor* FullSyncEnemy_Target(PlayState* play, Actor* actor) {
    return FullSyncEnemy_Role(play, actor) == FULLSYNC_OWNER
        ? Anchor::Instance->FullSyncTarget(play, actor) : &GET_PLAYER(play)->actor;
}
extern "C" void FullSyncEnemy_UpdateTarget(PlayState* play, Actor* actor) {
    if (FullSyncEnemy_Role(play, actor) != FULLSYNC_OWNER) return;
    Actor* target = FullSyncEnemy_Target(play, actor);
    actor->xzDistToPlayer = Actor_WorldDistXZToActor(actor, target);
    actor->yawTowardsPlayer = Actor_WorldYawTowardActor(actor, target);
    actor->yDistToPlayer = target->world.pos.y - actor->world.pos.y;
    const float dx = target->world.pos.x - actor->world.pos.x;
    const float dz = target->world.pos.z - actor->world.pos.z;
    actor->xyzDistToPlayerSq = dx * dx + dz * dz + actor->yDistToPlayer * actor->yDistToPlayer;
}

static bool CaptureEnemyPose(PlayState* play, Actor* actor, SkelAnime* skel, Collider* base, FullSyncEnemyState* s) {
    if (!s || !skel || !base || !skel->jointTable || skel->limbCount < 1 || skel->limbCount > 64) return false;
    s->health = actor->colChkInfo.health;
    s->params = actor->params;
    s->mode = skel->mode;
    s->limbCount = skel->limbCount;
    s->hard = (base->acFlags & AC_HARD) != 0;
    s->baseEnabled = ((base->atFlags & AT_ON) ? 1 : 0) | ((base->acFlags & AC_ON) ? 2 : 0) |
                     ((base->ocFlags1 & OC1_ON) ? 4 : 0);
    s->colType = base->colType;
    s->attention = (actor->flags & ACTOR_FLAG_ATTENTION_ENABLED) != 0;
    s->hostile = (actor->flags & ACTOR_FLAG_HOSTILE) != 0;
    s->drawUnculled = (actor->flags & ACTOR_FLAG_DRAW_CULLING_DISABLED) != 0;
    s->colorTimer = actor->colorFilterTimer;
    s->colorParams = actor->colorFilterParams;
    s->dropFlag = actor->dropFlag;
    // Only enable collisions on replicas that the owner actually submitted.
    for (int i = 0; i < play->colChkCtx.colATCount; ++i)
        if (play->colChkCtx.colAT[i] == base) s->at = 1;
    for (int i = 0; i < play->colChkCtx.colACCount; ++i)
        if (play->colChkCtx.colAC[i] == base) s->ac = 1;
    for (int i = 0; i < play->colChkCtx.colOCCount; ++i)
        if (play->colChkCtx.colOC[i] == base) s->oc = 1;
    s->position[0] = actor->world.pos.x;
    s->focus[0] = actor->focus.pos.x;
    s->scale[0] = actor->scale.x;
    s->velocity[0] = actor->velocity.x;
    s->worldRot[0] = actor->world.rot.x;
    s->shapeRot[0] = actor->shape.rot.x;
    s->position[1] = actor->world.pos.y;
    s->focus[1] = actor->focus.pos.y;
    s->scale[1] = actor->scale.y;
    s->velocity[1] = actor->velocity.y;
    s->worldRot[1] = actor->world.rot.y;
    s->shapeRot[1] = actor->shape.rot.y;
    s->position[2] = actor->world.pos.z;
    s->focus[2] = actor->focus.pos.z;
    s->scale[2] = actor->scale.z;
    s->velocity[2] = actor->velocity.z;
    s->worldRot[2] = actor->world.rot.z;
    s->shapeRot[2] = actor->shape.rot.z;
    for (int i = 0; i < skel->limbCount; ++i) {
        s->joints[3*i] = skel->jointTable[i].x;
        s->joints[3*i+1] = skel->jointTable[i].y;
        s->joints[3*i+2] = skel->jointTable[i].z;
    }
    s->speed = actor->speedXZ;
    s->gravity = actor->gravity;
    s->yOffset = actor->shape.yOffset;
    s->startFrame = skel->startFrame;
    s->endFrame = skel->endFrame;
    s->frame = skel->curFrame;
    s->playSpeed = skel->playSpeed;
    return true;
}

extern "C" int FullSyncEnemy_Capture(PlayState* play, Actor* actor, SkelAnime* skel,
                                     ColliderJntSph* collider, FullSyncEnemyState* s) {
    if (!collider || !collider->elements || collider->count < 1 || collider->count > 8 ||
        !CaptureEnemyPose(play, actor, skel, &collider->base, s)) return false;
    s->elementCount = collider->count;
    for (int i = 0; i < collider->count; ++i) {
        auto& elem = collider->elements[i];
        if (elem.info.bumperFlags & BUMP_ON) s->bumpMask |= 1u << i;
        if (elem.info.toucherFlags & TOUCH_ON) s->touchMask |= 1u << i;
        if (elem.info.ocElemFlags & OCELEM_ON) s->ocMask |= 1u << i;
        s->spheres[4*i] = elem.dim.worldSphere.center.x;
        s->spheres[4*i+1] = elem.dim.worldSphere.center.y;
        s->spheres[4*i+2] = elem.dim.worldSphere.center.z;
        s->spheres[4*i+3] = elem.dim.worldSphere.radius;
    }
    return true;
}

extern "C" void FullSyncEnemy_Publish(PlayState* play, Actor* actor, const FullSyncEnemyState* s) {
    if (s && FullSyncEnemy_Role(play, actor) == FULLSYNC_OWNER)
        Anchor::Instance->PublishEnemy(play, FullSyncMapActor_Id(play, actor), actor->id, *s);
}
extern "C" int FullSyncEnemy_Read(PlayState* play, Actor* actor, FullSyncEnemyState* s) {
    return s && FullSyncEnemy_Role(play, actor) == FULLSYNC_REPLICA &&
           Anchor::Instance->ReadEnemy(play, FullSyncMapActor_Id(play, actor), actor->id, *s);
}

static bool ApplyEnemyPose(Actor* actor, SkelAnime* skel, const FullSyncEnemyState* s, AnimationHeader* animation) {
    if (!s || !animation || !skel->jointTable || s->limbCount != skel->limbCount ||
        (actor->id != ACTOR_EN_CROW && actor->id != ACTOR_EN_BILI && actor->id != ACTOR_EN_TEST && s->params != actor->params)) return false;
    if (skel->animation != animation || skel->mode != s->mode ||
        skel->startFrame != s->startFrame || skel->endFrame != s->endFrame) {
        const float last = Animation_GetLastFrame(animation);
        if (s->startFrame < 0 || s->startFrame > last || s->endFrame < 0 || s->endFrame > last + 1) return false;
        Animation_Change(skel, animation, s->playSpeed, s->startFrame, s->endFrame, s->mode, 0.0f);
    }
    if (s->frame < 0 || s->frame > skel->animLength) return false;
    if (actor->id == ACTOR_EN_BILI) {
        if (s->params != -1 && s->params != 1) return false;
        actor->params = s->params;
    }
    if (actor->id == ACTOR_EN_CROW) {
        if (s->params < 0 || s->params > 1) return false;
        actor->params = s->params;
    }
    if (actor->id == ACTOR_EN_TEST) {
        if (s->params < 0 || s->params > 3) return false;
        actor->params = s->params;
    }
    actor->colChkInfo.health = s->health;
    actor->colorFilterTimer = s->colorTimer;
    actor->colorFilterParams = s->colorParams;
    actor->dropFlag = s->dropFlag;
    if (s->attention) actor->flags |= ACTOR_FLAG_ATTENTION_ENABLED;
    else actor->flags &= ~ACTOR_FLAG_ATTENTION_ENABLED;
    if (s->hostile) actor->flags |= ACTOR_FLAG_HOSTILE;
    else actor->flags &= ~ACTOR_FLAG_HOSTILE;
    if (s->drawUnculled) actor->flags |= ACTOR_FLAG_DRAW_CULLING_DISABLED;
    else actor->flags &= ~ACTOR_FLAG_DRAW_CULLING_DISABLED;
    actor->world.pos.x = s->position[0];
    actor->focus.pos.x = s->focus[0];
    actor->scale.x = s->scale[0];
    actor->velocity.x = s->velocity[0];
    actor->world.rot.x = s->worldRot[0];
    actor->shape.rot.x = s->shapeRot[0];
    actor->world.pos.y = s->position[1];
    actor->focus.pos.y = s->focus[1];
    actor->scale.y = s->scale[1];
    actor->velocity.y = s->velocity[1];
    actor->world.rot.y = s->worldRot[1];
    actor->shape.rot.y = s->shapeRot[1];
    actor->world.pos.z = s->position[2];
    actor->focus.pos.z = s->focus[2];
    actor->scale.z = s->scale[2];
    actor->velocity.z = s->velocity[2];
    actor->world.rot.z = s->worldRot[2];
    actor->shape.rot.z = s->shapeRot[2];
    actor->speedXZ = s->speed;
    actor->gravity = s->gravity;
    actor->shape.yOffset = s->yOffset;
    skel->curFrame = s->frame;
    skel->playSpeed = s->playSpeed;
    for (int i = 0; i < skel->limbCount; ++i) {
        skel->jointTable[i].x = s->joints[3*i];
        skel->jointTable[i].y = s->joints[3*i+1];
        skel->jointTable[i].z = s->joints[3*i+2];
    }
    return true;
}

extern "C" int FullSyncEnemy_Apply(PlayState* play, Actor* actor, SkelAnime* skel,
                                   ColliderJntSph* collider, const FullSyncEnemyState* s,
                                   AnimationHeader* animation) {
    if (!s || !collider || !collider->elements || s->elementCount != collider->count ||
        !ApplyEnemyPose(actor, skel, s, animation)) return false;
    collider->base.colType = s->colType;
    if (s->hard) collider->base.acFlags |= AC_HARD;
    else collider->base.acFlags &= ~AC_HARD;
    collider->base.acFlags = (collider->base.acFlags & ~AC_ON) | ((s->baseEnabled & 2) ? AC_ON : 0);
    collider->base.atFlags = (collider->base.atFlags & ~AT_ON) | ((s->baseEnabled & 1) ? AT_ON : 0);
    collider->base.ocFlags1 = (collider->base.ocFlags1 & ~OC1_ON) | ((s->baseEnabled & 4) ? OC1_ON : 0);
    for (int i = 0; i < collider->count; ++i) {
        auto& elem = collider->elements[i];
        elem.info.bumperFlags = (elem.info.bumperFlags & ~BUMP_ON) | ((s->bumpMask & (1u << i)) ? BUMP_ON : 0);
        elem.info.toucherFlags = (elem.info.toucherFlags & ~TOUCH_ON) | ((s->touchMask & (1u << i)) ? TOUCH_ON : 0);
        elem.info.ocElemFlags = (elem.info.ocElemFlags & ~OCELEM_ON) | ((s->ocMask & (1u << i)) ? OCELEM_ON : 0);
        elem.dim.worldSphere.center.x = s->spheres[4*i];
        elem.dim.worldSphere.center.y = s->spheres[4*i+1];
        elem.dim.worldSphere.center.z = s->spheres[4*i+2];
        elem.dim.worldSphere.radius = s->spheres[4*i+3];
    }
    return true;
}

extern "C" void FullSyncEnemy_ForwardCollisions(PlayState* play, Actor* actor, ColliderJntSph* collider) {
    if (FullSyncEnemy_Role(play, actor) != FULLSYNC_REPLICA) return;
    if (collider->base.acFlags & AC_HIT) {
        for (int i = 0; i < collider->count; ++i) {
            auto& info = collider->elements[i].info;
            if ((info.bumperFlags & BUMP_HIT) && info.acHitInfo && info.acHitInfo->toucher.dmgFlags) {
                Anchor::Instance->SendEnemyHit(play, FullSyncMapActor_Id(play, actor), actor->id, i,
                                               info.acHitInfo->toucher.dmgFlags);
                break;
            }
        }
    }
    if (collider->base.atFlags & (AT_HIT | AT_BOUNCED))
        Anchor::Instance->SendEnemyContact(play, FullSyncMapActor_Id(play, actor), actor->id,
                                           (collider->base.atFlags & AT_BOUNCED) != 0);
    // Clear even when a later snapshot is missing; replicas never consume their own hit.
    collider->base.acFlags &= ~(AC_HIT | AC_BOUNCED);
    collider->base.atFlags &= ~(AT_HIT | AT_BOUNCED);
    for (int i = 0; i < collider->count; ++i) {
        auto& info = collider->elements[i].info;
        info.bumperFlags &= ~BUMP_HIT;
        info.acHitInfo = nullptr;
        info.acHit = nullptr;
    }
}

extern "C" void FullSyncEnemy_RegisterColliders(PlayState* play, ColliderJntSph* collider,
                                                const FullSyncEnemyState* s) {
    if (s->at && s->health) CollisionCheck_SetAT(play, &play->colChkCtx, &collider->base);
    if (s->ac && s->health) CollisionCheck_SetAC(play, &play->colChkCtx, &collider->base);
    if (s->oc) CollisionCheck_SetOC(play, &play->colChkCtx, &collider->base);
}

extern "C" int FullSyncEnemy_InjectHit(PlayState* play, Actor* actor, ColliderJntSph* collider,
                                       ColliderInfo* synthetic) {
    if (!synthetic || FullSyncEnemy_Role(play, actor) != FULLSYNC_OWNER) return false;
    if (!actor->colChkInfo.health || !actor->colChkInfo.damageTable ||
        (collider->base.acFlags & AC_HIT)) return false;
    FullSyncEnemyHit hit{};
    if (!Anchor::Instance->PopEnemyHit(play, FullSyncMapActor_Id(play, actor), actor->id, hit)) return false;
    if (!(collider->base.acFlags & AC_ON) || hit.element < 0 || hit.element >= collider->count) return false;
    auto& info = collider->elements[hit.element].info;
    if (!(info.bumperFlags & BUMP_ON) || !(info.bumper.dmgFlags & hit.flags)) return false;
    int index = 0;
    for (u32 flags = hit.flags; flags > 1 && index < 31; flags >>= 1) ++index;
    const auto entry = actor->colChkInfo.damageTable->table[index];
    *synthetic = {};
    synthetic->toucher.dmgFlags = hit.flags;
    synthetic->toucher.damage = entry & 0xF;
    actor->colChkInfo.damage = (collider->base.acFlags & AC_HARD) ? 0 : entry & 0xF;
    actor->colChkInfo.damageEffect = (entry >> 4) & 0xF;
    collider->base.acFlags |= AC_HIT;
    info.bumperFlags |= BUMP_HIT;
    info.acHitInfo = synthetic;
    // No synthetic actor pointer: the supported native damage routines only
    // read the toucher flags and damage. Clear this stack reference immediately
    // after running the native damage routine.
    return true;
}
extern "C" void FullSyncEnemy_ClearInjectedHit(ColliderJntSph* collider, ColliderInfo* synthetic) {
    for (int i = 0; i < collider->count; ++i) {
        auto& info = collider->elements[i].info;
        if (info.acHitInfo == synthetic) {
            info.acHitInfo = nullptr;
            info.bumperFlags &= ~BUMP_HIT;
        }
    }
    collider->base.acFlags &= ~AC_HIT;
}
extern "C" int FullSyncEnemy_PopContact(PlayState* play, Actor* actor) {
    return FullSyncEnemy_Role(play, actor) == FULLSYNC_OWNER
        ? Anchor::Instance->PopEnemyContact(play, FullSyncMapActor_Id(play, actor), actor->id) : 0;
}

extern "C" void FullSyncEnemy_CaptureExtraCylinder(PlayState* play, ColliderCylinder* cylinder,
                                                   FullSyncEnemyState* s, int slot) {
    if (!s || !cylinder || slot < 0 || slot > 5) return;
    s16* cy = &s->cylinders[slot * 12];
    for (int i = 0; i < play->colChkCtx.colATCount; ++i)
        if (play->colChkCtx.colAT[i] == &cylinder->base) cy[0] |= 1;
    for (int i = 0; i < play->colChkCtx.colACCount; ++i)
        if (play->colChkCtx.colAC[i] == &cylinder->base) cy[0] |= 2;
    for (int i = 0; i < play->colChkCtx.colOCCount; ++i)
        if (play->colChkCtx.colOC[i] == &cylinder->base) cy[0] |= 4;
    cy[1] = ((cylinder->base.atFlags & AT_ON) ? 1 : 0) | ((cylinder->base.acFlags & AC_ON) ? 2 : 0) |
            ((cylinder->base.acFlags & AC_HARD) ? 4 : 0) | ((cylinder->base.ocFlags1 & OC1_ON) ? 8 : 0);
    cy[2] = cylinder->base.colType;
    cy[3] = ((cylinder->info.bumperFlags & BUMP_ON) ? 1 : 0) |
            ((cylinder->info.toucherFlags & TOUCH_ON) ? 2 : 0) |
            ((cylinder->info.ocElemFlags & OCELEM_ON) ? 4 : 0);
    cy[4] = cylinder->info.bumper.effect;
    cy[5] = cylinder->info.toucher.effect;
    cy[6] = cylinder->dim.pos.x;
    cy[7] = cylinder->dim.pos.y;
    cy[8] = cylinder->dim.pos.z;
    cy[9] = cylinder->dim.radius;
    cy[10] = cylinder->dim.height;
    cy[11] = cylinder->dim.yShift;
}

extern "C" void FullSyncEnemy_ApplyExtraCylinder(PlayState* play, ColliderCylinder* cylinder,
                                                 const FullSyncEnemyState* s, int slot) {
    if (!s || !cylinder || slot < 0 || slot > 5) return;
    const s16* cy = &s->cylinders[slot * 12];
    cylinder->base.atFlags = (cylinder->base.atFlags & ~AT_ON) | ((cy[1] & 1) ? AT_ON : 0);
    cylinder->base.acFlags = (cylinder->base.acFlags & ~(AC_ON | AC_HARD)) |
                             ((cy[1] & 2) ? AC_ON : 0) | ((cy[1] & 4) ? AC_HARD : 0);
    cylinder->base.ocFlags1 = (cylinder->base.ocFlags1 & ~OC1_ON) | ((cy[1] & 8) ? OC1_ON : 0);
    cylinder->base.colType = cy[2];
    cylinder->info.bumperFlags = (cylinder->info.bumperFlags & ~BUMP_ON) | ((cy[3] & 1) ? BUMP_ON : 0);
    cylinder->info.toucherFlags = (cylinder->info.toucherFlags & ~TOUCH_ON) | ((cy[3] & 2) ? TOUCH_ON : 0);
    cylinder->info.ocElemFlags = (cylinder->info.ocElemFlags & ~OCELEM_ON) | ((cy[3] & 4) ? OCELEM_ON : 0);
    cylinder->info.bumper.effect = cy[4];
    cylinder->info.toucher.effect = cy[5];
    cylinder->dim.pos.x = cy[6];
    cylinder->dim.pos.y = cy[7];
    cylinder->dim.pos.z = cy[8];
    cylinder->dim.radius = cy[9];
    cylinder->dim.height = cy[10];
    cylinder->dim.yShift = cy[11];
    // A dying Biri can still discharge electricity. Use native registration,
    // not a blanket health check that would remove this attack.
    if (cy[0] & 1) CollisionCheck_SetAT(play, &play->colChkCtx, &cylinder->base);
    if (cy[0] & 2) CollisionCheck_SetAC(play, &play->colChkCtx, &cylinder->base);
    if (cy[0] & 4) CollisionCheck_SetOC(play, &play->colChkCtx, &cylinder->base);
}
extern "C" int FullSyncEnemy_CaptureCylinder(PlayState* play, Actor* actor, SkelAnime* skel,
                                             ColliderCylinder* cylinder, FullSyncEnemyState* s) {
    if (!cylinder || !CaptureEnemyPose(play, actor, skel, &cylinder->base, s)) return false;
    s->elementCount = 1;
    FullSyncEnemy_CaptureExtraCylinder(play, cylinder, s, 0);
    return true;
}
extern "C" int FullSyncEnemy_ApplyCylinder(PlayState* play, Actor* actor, SkelAnime* skel,
                                           ColliderCylinder* cylinder, const FullSyncEnemyState* s,
                                           AnimationHeader* animation) {
    if (!s || !cylinder || s->elementCount != 1 || !ApplyEnemyPose(actor, skel, s, animation)) return false;
    FullSyncEnemy_ApplyExtraCylinder(play, cylinder, s, 0);
    return true;
}
extern "C" void FullSyncEnemy_ForwardCylinder(PlayState* play, Actor* actor, ColliderCylinder* cylinder, int element) {
    if (!cylinder || FullSyncEnemy_Role(play, actor) != FULLSYNC_REPLICA) return;
    auto& info = cylinder->info;
    if ((cylinder->base.acFlags & AC_HIT) && (info.bumperFlags & BUMP_HIT) &&
        info.acHitInfo && info.acHitInfo->toucher.dmgFlags)
        Anchor::Instance->SendEnemyHit(play, FullSyncMapActor_Id(play, actor), actor->id, element,
                                      info.acHitInfo->toucher.dmgFlags);
    if (cylinder->base.atFlags & (AT_HIT | AT_BOUNCED))
        Anchor::Instance->SendEnemyContact(play, FullSyncMapActor_Id(play, actor), actor->id,
                                          (cylinder->base.atFlags & AT_BOUNCED) != 0);
    cylinder->base.atFlags &= ~(AT_HIT | AT_BOUNCED);
    cylinder->base.acFlags &= ~(AC_HIT | AC_BOUNCED);
    info.bumperFlags &= ~BUMP_HIT;
    info.acHitInfo = nullptr;
    info.acHit = nullptr;
}
static bool InjectEnemyNative(Actor* actor, Collider* base, ColliderInfo* info, u32 flags, ColliderInfo* synthetic) {
    if (!actor->colChkInfo.damageTable || !actor->colChkInfo.health || !(base->acFlags & AC_ON) ||
        (base->acFlags & AC_HIT) || !(info->bumperFlags & BUMP_ON) || !(info->bumper.dmgFlags & flags)) return false;
    int index = 0;
    for (u32 bits = flags; bits > 1 && index < 31; bits >>= 1) ++index;
    const auto entry = actor->colChkInfo.damageTable->table[index];
    *synthetic = {};
    synthetic->toucher.dmgFlags = flags;
    synthetic->toucher.damage = entry & 0xF;
    actor->colChkInfo.damage = (base->acFlags & AC_HARD) ? 0 : entry & 0xF;
    actor->colChkInfo.damageEffect = (entry >> 4) & 0xF;
    base->acFlags |= AC_HIT;
    if (base->acFlags & AC_HARD) base->acFlags |= AC_BOUNCED;
    base->ac = nullptr;
    info->bumperFlags |= BUMP_HIT;
    info->acHitInfo = synthetic;
    return true;
}
extern "C" int FullSyncEnemy_InjectCylinder(PlayState* play, Actor* actor, ColliderCylinder* cylinder,
                                            ColliderInfo* synthetic) {
    if (!synthetic || !cylinder || (cylinder->base.acFlags & AC_HIT) ||
        FullSyncEnemy_Role(play, actor) != FULLSYNC_OWNER) return false;
    FullSyncEnemyHit hit{};
    if (!Anchor::Instance->PopEnemyHit(play, FullSyncMapActor_Id(play, actor), actor->id, hit) || hit.element != 0) return false;
    return InjectEnemyNative(actor, &cylinder->base, &cylinder->info, hit.flags, synthetic);
}
extern "C" void FullSyncEnemy_ClearCylinder(ColliderCylinder* cylinder, ColliderInfo* synthetic) {
    if (cylinder && cylinder->info.acHitInfo == synthetic) {
        cylinder->info.acHitInfo = nullptr;
        cylinder->info.bumperFlags &= ~BUMP_HIT;
        cylinder->base.acFlags &= ~(AC_HIT | AC_BOUNCED);
    }
}
extern "C" int FullSyncEnemy_InjectMulti(PlayState* play, Actor* actor, ColliderJntSph* spheres,
                                         ColliderCylinder* body, ColliderCylinder* tail, ColliderInfo* synthetic) {
    if (!synthetic || !spheres || !body || !tail || (spheres->base.acFlags & (AC_HIT | AC_BOUNCED)) ||
        (body->base.acFlags & AC_HIT) || (tail->base.acFlags & AC_HIT) ||
        FullSyncEnemy_Role(play, actor) != FULLSYNC_OWNER) return false;
    FullSyncEnemyHit hit{};
    if (!Anchor::Instance->PopEnemyHit(play, FullSyncMapActor_Id(play, actor), actor->id, hit)) return false;
    if (hit.element >= 0 && hit.element < spheres->count)
        return InjectEnemyNative(actor, &spheres->base, &spheres->elements[hit.element].info, hit.flags, synthetic);
    ColliderCylinder* target = hit.element == 4 ? body : hit.element == 5 ? tail : nullptr;
    return target && InjectEnemyNative(actor, &target->base, &target->info, hit.flags, synthetic);
}

extern "C" int FullSyncEnemy_InjectCylinderArray(PlayState* play, Actor* actor, ColliderCylinder* cylinders,
                                                 int count, ColliderInfo* synthetic) {
    if (!synthetic || !cylinders || count < 1 || count > 6 ||
        FullSyncEnemy_Role(play, actor) != FULLSYNC_OWNER) return false;
    for (int i = 0; i < count; ++i) if (cylinders[i].base.acFlags & AC_HIT) return false;
    FullSyncEnemyHit hit{};
    if (!Anchor::Instance->PopEnemyHit(play, FullSyncMapActor_Id(play, actor), actor->id, hit) ||
        hit.element < 0 || hit.element >= count) return false;
    ColliderCylinder* cy = &cylinders[hit.element];
    // A remote stick attack can use a different native stick swing filter.
    // It has already passed collision detection on the replica.
    const u32 oldMask = cy->info.bumper.dmgFlags;
    if (actor->id == ACTOR_EN_ST && (hit.flags & 2)) cy->info.bumper.dmgFlags |= 2;
    const bool injected = InjectEnemyNative(actor, &cy->base, &cy->info, hit.flags, synthetic);
    cy->info.bumper.dmgFlags = oldMask;
    return injected;
}
extern "C" void FullSyncEnemy_SendContact(PlayState* play, Actor* actor, int bounced) {
    if (FullSyncEnemy_Role(play, actor) == FULLSYNC_REPLICA)
        Anchor::Instance->SendEnemyContact(play, FullSyncMapActor_Id(play, actor), actor->id, bounced != 0);
}

extern "C" void FullSyncEnemy_CapturePolygons(PlayState* play, ColliderQuad* attack, ColliderTris* armor,
                                               FullSyncEnemyState* s) {
    if (!s) return;
    if (attack) {
        for (int i = 0; i < play->colChkCtx.colATCount; ++i)
            if (play->colChkCtx.colAT[i] == &attack->base) s->polygonFlags |= 1;
        for (int v = 0; v < 4; ++v) {
            s->polygonVertices[v*3] = attack->dim.quad[v].x;
            s->polygonVertices[v*3+1] = attack->dim.quad[v].y;
            s->polygonVertices[v*3+2] = attack->dim.quad[v].z;
        }
    }
    if (armor && armor->elements && armor->count == 3) {
        for (int i = 0; i < play->colChkCtx.colACCount; ++i)
            if (play->colChkCtx.colAC[i] == &armor->base) s->polygonFlags |= 2;
        for (int t = 0; t < 3; ++t) {
            for (int v = 0; v < 3; ++v) {
                const auto& vertex = armor->elements[t].dim.vtx[v];
                const int k = 12 + t*9 + v*3;
                s->polygonVertices[k] = vertex.x;
                s->polygonVertices[k+1] = vertex.y;
                s->polygonVertices[k+2] = vertex.z;
            }
        }
    }
}
extern "C" void FullSyncEnemy_ApplyPolygons(PlayState* play, ColliderQuad* attack, ColliderTris* armor,
                                             const FullSyncEnemyState* s) {
    if (!s) return;
    if (attack) {
        Vec3f v[4];
        for (int i = 0; i < 4; ++i) v[i] = Vec3f{s->polygonVertices[i*3], s->polygonVertices[i*3+1], s->polygonVertices[i*3+2]};
        Collider_SetQuadVertices(attack, &v[0], &v[1], &v[2], &v[3]);
        if (s->polygonFlags & 1) CollisionCheck_SetAT(play, &play->colChkCtx, &attack->base);
    }
    if (armor && armor->elements && armor->count == 3) {
        for (int t = 0; t < 3; ++t) {
            Vec3f v[3];
            for (int i = 0; i < 3; ++i) {
                const int k = 12 + t*9 + i*3;
                v[i] = Vec3f{s->polygonVertices[k], s->polygonVertices[k+1], s->polygonVertices[k+2]};
            }
            Collider_SetTrisVertices(armor, t, &v[0], &v[1], &v[2]);
        }
        if (s->polygonFlags & 2) CollisionCheck_SetAC(play, &play->colChkCtx, &armor->base);
    }
}
extern "C" void FullSyncEnemy_ForwardQuad(PlayState* play, Actor* actor, ColliderQuad* attack) {
    if (!attack || FullSyncEnemy_Role(play, actor) != FULLSYNC_REPLICA) return;
    if (attack->base.atFlags & (AT_HIT | AT_BOUNCED))
        FullSyncEnemy_SendContact(play, actor, (attack->base.atFlags & AT_BOUNCED) != 0);
    attack->base.atFlags &= ~(AT_HIT | AT_BOUNCED);
}
extern "C" void FullSyncEnemy_ForwardArmor(PlayState* play, Actor* actor, ColliderTris* armor) {
    if (!armor || !armor->elements || FullSyncEnemy_Role(play, actor) != FULLSYNC_REPLICA) return;
    if (armor->base.acFlags & (AC_HIT | AC_BOUNCED)) {
        for (int i = 0; i < armor->count && i < 3; ++i) {
            auto& info = armor->elements[i].info;
            if ((info.bumperFlags & BUMP_HIT) && info.acHitInfo && info.acHitInfo->toucher.dmgFlags) {
                Anchor::Instance->SendEnemyHit(play, FullSyncMapActor_Id(play, actor), actor->id, 6+i,
                                               info.acHitInfo->toucher.dmgFlags);
                break;
            }
        }
    }
    armor->base.acFlags &= ~(AC_HIT | AC_BOUNCED);
    for (int i = 0; i < armor->count; ++i) {
        armor->elements[i].info.bumperFlags &= ~BUMP_HIT;
        armor->elements[i].info.acHitInfo = nullptr;
        armor->elements[i].info.acHit = nullptr;
    }
}
extern "C" int FullSyncEnemy_InjectArmored(PlayState* play, Actor* actor, ColliderJntSph* body, ColliderTris* armor,
                                           ColliderInfo* synthetic) {
    if (!synthetic || !body || !armor || !armor->elements || !body->elements ||
        (body->base.acFlags & AC_HIT) || (armor->base.acFlags & (AC_HIT | AC_BOUNCED)) ||
        FullSyncEnemy_Role(play, actor) != FULLSYNC_OWNER) return false;
    FullSyncEnemyHit hit{};
    if (!Anchor::Instance->PopEnemyHit(play, FullSyncMapActor_Id(play, actor), actor->id, hit)) return false;
    if (hit.element >= 0 && hit.element < body->count)
        return InjectEnemyNative(actor, &body->base, &body->elements[hit.element].info, hit.flags, synthetic);
    const int i = hit.element - 6;
    return i >= 0 && i < armor->count && InjectEnemyNative(actor, &armor->base, &armor->elements[i].info, hit.flags, synthetic);
}
extern "C" void FullSyncEnemy_ClearArmor(ColliderTris* armor, ColliderInfo* synthetic) {
    if (!armor || !armor->elements) return;
    for (int i = 0; i < armor->count; ++i) {
        auto& info = armor->elements[i].info;
        if (info.acHitInfo == synthetic) {
            info.acHitInfo = nullptr;
            info.bumperFlags &= ~BUMP_HIT;
            armor->base.acFlags &= ~(AC_HIT | AC_BOUNCED);
        }
    }
}

extern "C" int FullSyncEnemy_InjectCylinderPointers(PlayState* play, Actor* actor, ColliderCylinder** cylinders,
                                                    int count, ColliderInfo* synthetic) {
    if (!synthetic || !cylinders || count < 1 || count > 6 || FullSyncEnemy_Role(play, actor) != FULLSYNC_OWNER)
        return false;
    for (int i = 0; i < count; ++i)
        if (!cylinders[i] || (cylinders[i]->base.acFlags & (AC_HIT | AC_BOUNCED))) return false;
    FullSyncEnemyHit hit{};
    if (!Anchor::Instance->PopEnemyHit(play, FullSyncMapActor_Id(play, actor), actor->id, hit) ||
        hit.element < 0 || hit.element >= count) return false;
    auto* cy = cylinders[hit.element];
    return InjectEnemyNative(actor, &cy->base, &cy->info, hit.flags, synthetic);
}

u32 Anchor::SendEnemyBomb(PlayState* play, u32 id, s16 type, const Vec3f& position) {
    if (FullSyncRole(play) != FULLSYNC_REPLICA || !id || type != ACTOR_EN_DODONGO) return 0;
    if (++fullSyncNextBombRequest == 0) ++fullSyncNextBombRequest;
    auto packet = MakeFullSyncPacket("FULLSYNC_ENEMY_BOMB");
    packet["actor"] = id;
    packet["actorType"] = type;
    packet["position"] = {position.x, position.y, position.z};
    packet["request"] = fullSyncNextBombRequest;
    SendJsonToRemote(packet);
    return fullSyncNextBombRequest;
}
bool Anchor::PopEnemyBomb(PlayState* play, u32 id, s16 type, FullSyncEnemyBomb& bomb) {
    const auto key = FullSyncEnemyKey(id, type);
    if (FullSyncRole(play) != FULLSYNC_OWNER || !fullSyncEnemies.contains(key)) return false;
    auto& entry = fullSyncEnemies.at(key);
    if (entry.bombs.empty()) return false;
    bomb = entry.bombs.front();
    entry.bombs.pop();
    return true;
}
bool Anchor::EnemyBombAccepted(const FullSyncEnemyState& state, u32 request) const {
    return request && state.bombRequest == request && state.bombSender == ownClientId;
}
extern "C" u32 FullSyncEnemy_SendBomb(PlayState* play, Actor* actor, const Vec3f* position) {
    if (position && FullSyncEnemy_Role(play, actor) == FULLSYNC_REPLICA)
        return Anchor::Instance->SendEnemyBomb(play, FullSyncMapActor_Id(play, actor), actor->id, *position);
    return 0;
}
extern "C" int FullSyncEnemy_PopBomb(PlayState* play, Actor* actor, FullSyncEnemyBomb* bomb) {
    return bomb && FullSyncEnemy_Role(play, actor) == FULLSYNC_OWNER &&
        Anchor::Instance->PopEnemyBomb(play, FullSyncMapActor_Id(play, actor), actor->id, *bomb);
}
extern "C" int FullSyncEnemy_BombAccepted(PlayState* play, Actor* actor, const FullSyncEnemyState* state, u32 request) {
    return state && FullSyncEnemy_Role(play, actor) == FULLSYNC_REPLICA &&
        Anchor::Instance->EnemyBombAccepted(*state, request);
}
