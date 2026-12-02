#include <nlohmann/json.hpp>

#include "soh/Network/Anchor/Anchor.h"
#include "soh/Enhancements/game-interactor/GameInteractionEffect.h"
#include "soh/Network/Anchor/FullSyncFlags.h"

extern "C" {
#include "functions.h"
extern PlayState* gPlayState;
}

/**
 * SET_FLAG
 *
 * Fired when a flag is set in the save context
 */

void Anchor::SendPacket_SetFlag(s16 sceneNum, s16 flagType, s16 flag) {
    if (!IsSaveLoaded() || !roomState.syncItemsAndFlags || isProcessingIncomingPacket) {
        return;
    }

    if (sceneNum != SCENE_ID_MAX) {
        if (!FullSyncFlags::ValidScene(sceneNum, flagType, flag) ||
            FullSyncFlags::IsLocal(sceneNum, flagType, flag)) return;
        if (FullSyncFlags::IsTransient(flagType, flag) &&
            CVarGetInteger(CVAR_REMOTE_ANCHOR("FullSyncAuthority"), 0)) {
            SendFullSyncTempFlag(sceneNum, flagType, flag, true);
            return;
        }
    }
    nlohmann::json payload;
    payload["type"] = SET_FLAG;
    payload["targetTeamId"] = CVarGetString(CVAR_REMOTE_ANCHOR("TeamId"), "default");
    if (sceneNum == SCENE_ID_MAX || !FullSyncFlags::IsTransient(flagType, flag)) {
        payload["addToQueue"] = true;
    }
    payload["sceneNum"] = sceneNum;
    payload["flagType"] = flagType;
    payload["flag"] = flag;

    SendJsonToRemote(payload);
}

void Anchor::HandlePacket_SetFlag(nlohmann::json payload) {
    if (!IsSaveLoaded() || !roomState.syncItemsAndFlags) {
        return;
    }

    s16 sceneNum = payload.at("sceneNum").get<s16>();
    s16 flagType = payload.at("flagType").get<s16>();
    s16 flag = payload.at("flag").get<s16>();

    // sceneNum == SCENE_ID_MAX is a sentinel meaning "global flag" (handled below); only larger
    // values would index gSaveContext.sceneFlags out of bounds.
    if (sceneNum < 0 || sceneNum > SCENE_ID_MAX) {
        SPDLOG_ERROR("[Anchor] SET_FLAG: sceneNum {} out of range", sceneNum);
        return;
    }

    if (sceneNum == SCENE_ID_MAX) {
        GameInteractionEffect::SetFlag effect;
        effect.parameters[0] = flagType;
        effect.parameters[1] = flag;
        effect.Apply();

        // Special case: If King Zora moved, and the player has Ruto's Letter, convert it to an empty bottle
        if (flagType == FLAG_EVENT_CHECK_INF && flag == EVENTCHKINF_KING_ZORA_MOVED &&
            Inventory_HasSpecificBottle(ITEM_LETTER_RUTO)) {
            Inventory_ReplaceItem(gPlayState, ITEM_LETTER_RUTO, ITEM_BOTTLE);
        }
    } else {
        if (!FullSyncFlags::ValidScene(sceneNum, flagType, flag) ||
            FullSyncFlags::IsLocal(sceneNum, flagType, flag)) return;
        // FullSync clients accept transient flags only from the new live scope.
        if (FullSyncFlags::IsTransient(flagType, flag) &&
            CVarGetInteger(CVAR_REMOTE_ANCHOR("FullSyncAuthority"), 0)) return;

        GameInteractionEffect::SetSceneFlag effect;
        effect.parameters[0] = sceneNum;
        effect.parameters[1] = flagType;
        effect.parameters[2] = flag;
        effect.Apply();
    }
}
