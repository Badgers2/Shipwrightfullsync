#include "Anchor.h"
#include "soh/Enhancements/game-interactor/GameInteractionEffect.h"
#include "FullSyncFlags.h"

extern "C" {
#include "variables.h"
extern PlayState* gPlayState;
}

void Anchor::SendFullSyncTempFlag(s16 scene, s16 type, s16 flag, bool set) {
    if (!IsSaveLoaded() || gPlayState->sceneNum != scene || gPlayState->roomCtx.curRoom.num < 0 ||
        !FullSyncFlags::ValidScene(scene, type, flag) || !FullSyncFlags::IsTransient(type, flag)) return;
    auto local = PrepClientState();
    // Ensure server membership is current before this transient action.
    SendPacket_UpdateClientState();
    SendJsonToRemote({{"type", "FULLSYNC_TEMP_FLAG"}, {"version", 1},
                      {"seed", local.at("seed")}, {"scene", scene},
                      {"room", gPlayState->roomCtx.curRoom.num},
                      {"flagKind", type == FLAG_SCENE_SWITCH ? "switch" : "collectible"},
                      {"flag", flag}, {"set", set}});
}

void Anchor::HandlePacket_FullSyncTempFlag(const nlohmann::json& payload) {
    if (!IsSaveLoaded() || !roomState.syncItemsAndFlags ||
        !CVarGetInteger(CVAR_REMOTE_ANCHOR("FullSyncAuthority"), 0)) return;
    if (payload.at("version") != 1 || payload.at("scene") != gPlayState->sceneNum ||
        payload.at("seed") != PrepClientState().at("seed") || !payload.at("set").is_boolean() ||
        !payload.at("flag").is_number_integer() || !payload.at("room").is_number_integer()) return;
    const auto rawFlag = payload.at("flag").get<int>();
    const auto sourceRoom = payload.at("room").get<int>();
    if (rawFlag < 32 || rawFlag >= 64 || sourceRoom < 0 || sourceRoom > 127) return;
    const auto kind = payload.at("flagKind").get<std::string>();
    if (kind != "switch" && kind != "collectible") return;
    const s16 type = kind == "switch" ? FLAG_SCENE_SWITCH : FLAG_SCENE_COLLECTIBLE;
    if (!FullSyncFlags::ValidScene(gPlayState->sceneNum, type, rawFlag) ||
        FullSyncFlags::IsLocal(gPlayState->sceneNum, type, rawFlag)) return;
    if (kind == "switch" && rawFlag >= 0x38 && sourceRoom != gPlayState->roomCtx.curRoom.num) return;

    // Raw transient bits only. Never mark a room permanently clear or write
    // temporary switches/collectibles into the team save.
    u32& bits = kind == "switch" ? gPlayState->actorCtx.flags.tempSwch : gPlayState->actorCtx.flags.tempCollect;
    const u32 mask = 1u << (rawFlag - 32);
    if (payload.at("set").get<bool>()) bits |= mask;
    else bits &= ~mask;
}
