#include "Anchor.h"
#include "FullSyncCutscene.h"
#include <cmath>
#include <utility>

extern "C" {
#include "functions.h"
extern PlayState* gPlayState;
}

namespace {
bool NativeCutscene(PlayState* play) {
    return play->csCtx.state != CS_STATE_IDLE || gSaveContext.cutsceneTrigger != 0 ||
           gSaveContext.cutsceneIndex >= 0xFFF0 ||
           (Play_GetActiveCamId(play) != CAM_ID_MAIN && Player_InCsMode(play));
}
bool Transitioning(PlayState* play) {
    return play->transitionTrigger != TRANS_TRIGGER_OFF || play->transitionMode != TRANS_MODE_OFF;
}
bool CanFollow(PlayState* play) {
    return !NativeCutscene(play) && !Transitioning(play) && !Player_InCsMode(play) &&
           play->pauseCtx.state == 0 && play->pauseCtx.debugState == 0 &&
           play->gameOverCtx.state == GAMEOVER_INACTIVE && play->msgCtx.msgMode == MSGMODE_NONE;
}
bool ReadVec(const nlohmann::json& j, Vec3f& v, double limit) {
    if (!j.is_array() || j.size() != 3) return false;
    float values[3];
    for (int i = 0; i < 3; ++i) {
        if (!j[i].is_number()) return false;
        double value = j[i].get<double>();
        if (!std::isfinite(value) || std::abs(value) > limit) return false;
        values[i] = static_cast<float>(value);
    }
    v = Vec3f{values[0], values[1], values[2]};
    return true;
}
bool ValidView(Vec3f eye, Vec3f at, Vec3f up, f32 fov) {
    const double x = at.x - eye.x, y = at.y - eye.y, z = at.z - eye.z;
    const double length = x*x+y*y+z*z;
    const double upLength = up.x*up.x+up.y*up.y+up.z*up.z;
    const double dot = x*up.x+y*up.y+z*up.z;
    return std::isfinite(length) && std::isfinite(upLength) &&
           length > 0.01 && upLength > 0.01 && upLength < 4.0 &&
           dot*dot < length*upLength*0.9999 && std::isfinite(fov) && fov >= 10 && fov <= 120;
}
}

bool Anchor::FullSyncCutsceneEnabled() {
    return isConnected && IsSaveLoaded() && roomState.syncItemsAndFlags &&
           CVarGetInteger(CVAR_REMOTE_ANCHOR("FullSyncAuthority"), 0);
}
void Anchor::ResetFullSyncCutsceneView() {
    fullSyncCutsceneView = {};
    fullSyncCutsceneSending = false;
}
void Anchor::ResetFullSyncCutscene() {
    ResetFullSyncCutsceneView();
    fullSyncCutsceneProgress.clear();
    fullSyncCutsceneSnapshotPending = false;
    fullSyncCutsceneHolding = false;
    fullSyncCutsceneIdleFrames = 0;
    fullSyncCutsceneFile = -1;
    fullSyncCutsceneTeam.clear();
    fullSyncCutsceneDismissed.clear();
}
bool Anchor::StageFullSyncCutsceneProgress(const nlohmann::json& payload) {
    const auto type = payload.at("type").get<std::string>();
    // Transient switches and local-only flags have already been filtered by
    // their sender. Do not delay live combat, movement, or camera traffic.
    if (type != GIVE_ITEM && type != SET_FLAG && type != UNSET_FLAG &&
        type != SET_CHECK_STATUS && type != UPDATE_DUNGEON_ITEMS &&
        type != GAME_COMPLETE && type != UPDATE_TEAM_STATE) return false;
    // Non-progression packets can be sent from the network thread; don't
    // inspect the live game or touch its staging queue for those packets.
    if (fullSyncCutsceneFlushing || !FullSyncCutsceneEnabled()) return false;
    // Explicit team reset must never be mistaken for a save snapshot.
    if (type == UPDATE_TEAM_STATE &&
        (!payload.contains("state") || payload.at("state").empty())) return false;
    const auto scope = PrepClientState();
    const auto seed = scope.at("seed").get<u32>();
    const auto team = scope.at("teamId").get<std::string>();
    if (fullSyncCutsceneFile != gSaveContext.fileNum || fullSyncCutsceneSeed != seed ||
        fullSyncCutsceneTeam != team) {
        ResetFullSyncCutscene();
        fullSyncCutsceneFile = gSaveContext.fileNum;
        fullSyncCutsceneSeed = seed;
        fullSyncCutsceneTeam = team;
    }
    if (NativeCutscene(gPlayState)) {
        fullSyncCutsceneHolding = true;
        fullSyncCutsceneIdleFrames = 0;
    }
    if (type == UPDATE_TEAM_STATE) {
        // Capture a fresh snapshot at completion, not the intermediate save.
        fullSyncCutsceneSnapshotPending = true;
    } else {
        fullSyncCutsceneProgress.push_back(payload);
    }
    return true;
}
void Anchor::TickFullSyncCutscene(PlayState* play) {
    if (!FullSyncCutsceneEnabled() || play != gPlayState) {
        ResetFullSyncCutscene();
        return;
    }
    const auto scope = PrepClientState();
    const auto seed = scope.at("seed").get<u32>();
    const auto team = scope.at("teamId").get<std::string>();
    if (fullSyncCutsceneFile != gSaveContext.fileNum || fullSyncCutsceneSeed != seed ||
        fullSyncCutsceneTeam != team) {
        ResetFullSyncCutscene();
        fullSyncCutsceneFile = gSaveContext.fileNum;
        fullSyncCutsceneSeed = seed;
        fullSyncCutsceneTeam = team;
    }
    const bool active = NativeCutscene(play);
    const bool transitioning = Transitioning(play);
    if (active) {
        fullSyncCutsceneHolding = true;
        fullSyncCutsceneIdleFrames = 0;
    } else if (fullSyncCutsceneHolding) {
        // Follow chained story cutscenes through loading/fade transitions.
        if (transitioning) fullSyncCutsceneIdleFrames = 0;
        else if (++fullSyncCutsceneIdleFrames >= 12) fullSyncCutsceneHolding = false;
    }
    if (!fullSyncCutsceneHolding && !transitioning &&
        (!fullSyncCutsceneProgress.empty() || fullSyncCutsceneSnapshotPending)) {
        auto pending = std::move(fullSyncCutsceneProgress);
        fullSyncCutsceneProgress.clear();
        const bool snapshot = fullSyncCutsceneSnapshotPending;
        fullSyncCutsceneSnapshotPending = false;
        fullSyncCutsceneFlushing = true;
        for (auto& packet : pending) SendJsonToRemote(std::move(packet));
        if (snapshot) SendPacket_UpdateTeamState();
        fullSyncCutsceneFlushing = false;
    }

    const int scene = play->sceneNum;
    const int room = play->roomCtx.curRoom.num;
    const int layer = gSaveContext.sceneLayer;
    const int age = gSaveContext.linkAge;
    auto sendCamera = [&](bool ended) {
        nlohmann::json packet = {
            {"type", "FULLSYNC_CUTSCENE_CAMERA"}, {"version", 1}, {"quiet", true},
            {"seed", seed}, {"scene", scene}, {"room", room}, {"layer", layer},
            {"age", age}, {"serial", fullSyncCutsceneSerial}, {"ended", ended}
        };
        if (!ended) {
            const auto& view = play->view;
            if (!ValidView(view.eye, view.lookAt, view.up, view.fovy)) return;
            packet["eye"] = {view.eye.x, view.eye.y, view.eye.z};
            packet["at"] = {view.lookAt.x, view.lookAt.y, view.lookAt.z};
            packet["up"] = {view.up.x, view.up.y, view.up.z};
            packet["fov"] = view.fovy;
        }
        SendJsonToRemote(std::move(packet));
    };
    const bool sameScope = scene == fullSyncCutsceneSendScene && room == fullSyncCutsceneSendRoom &&
                           layer == fullSyncCutsceneSendLayer && age == fullSyncCutsceneSendAge;
    const bool broadcast = active && !transitioning && room >= 0 && layer >= 0 && layer <= 255 &&
                           (age == 0 || age == 1);
    if (fullSyncCutsceneSending && (!broadcast || !sameScope)) {
        if (sameScope) sendCamera(true);
        fullSyncCutsceneSending = false;
    }
    if (broadcast) {
        if (!fullSyncCutsceneSending) {
            if (++fullSyncCutsceneSerial == 0) ++fullSyncCutsceneSerial;
            fullSyncCutsceneSending = true;
            fullSyncCutsceneSendScene = scene;
            fullSyncCutsceneSendRoom = room;
            fullSyncCutsceneSendLayer = layer;
            fullSyncCutsceneSendAge = age;
            fullSyncCutsceneFrame = 0;
            SendPacket_UpdateClientState();
        }
        if ((fullSyncCutsceneFrame++ % 2) == 0) sendCamera(false);
    }
}
void Anchor::HandlePacket_FullSyncCutscene(const nlohmann::json& payload) {
    if (!FullSyncCutsceneEnabled() || payload.at("version") != 1) return;
    const auto sender = payload.at("clientId").get<u32>();
    const auto serial = payload.at("serial").get<u32>();
    if (!serial || !sender || sender == ownClientId || !clients.contains(sender)) return;
    const auto& client = clients.at(sender);
    const auto local = PrepClientState();
    if (client.teamId != local.at("teamId").get<std::string>() || client.clientVersion != clientVersion ||
        !client.fullSync || payload.at("seed") != local.at("seed") ||
        payload.at("scene") != gPlayState->sceneNum ||
        payload.at("room") != gPlayState->roomCtx.curRoom.num ||
        payload.at("layer") != gSaveContext.sceneLayer || payload.at("age") != gSaveContext.linkAge) return;
    if (payload.at("ended").get<bool>()) {
        if (fullSyncCutsceneView.sender == sender && fullSyncCutsceneView.serial == serial)
            fullSyncCutsceneView = {};
        return;
    }
    if (fullSyncCutsceneDismissed.contains(sender) && fullSyncCutsceneDismissed.at(sender) == serial) return;
    if (fullSyncCutsceneView.sender && fullSyncCutsceneView.sender != sender &&
        std::chrono::steady_clock::now() - fullSyncCutsceneView.received < std::chrono::seconds(2)) return;
    CutsceneView view;
    view.sender = sender;
    view.serial = serial;
    view.scene = payload.at("scene").get<int>();
    view.room = payload.at("room").get<int>();
    view.layer = payload.at("layer").get<int>();
    view.age = payload.at("age").get<int>();
    view.seed = payload.at("seed").get<u32>();
    view.fov = payload.at("fov").get<f32>();
    if (!ReadVec(payload.at("eye"), view.eye, 100000) || !ReadVec(payload.at("at"), view.at, 100000) ||
        !ReadVec(payload.at("up"), view.up, 2) || !ValidView(view.eye, view.at, view.up, view.fov)) return;
    view.received = std::chrono::steady_clock::now();
    fullSyncCutsceneView = view;
}
bool Anchor::FullSyncCutsceneGetView(PlayState* play, Vec3f& eye, Vec3f& at, Vec3f& up, f32& fov) {
    if (!FullSyncCutsceneEnabled() || play != gPlayState || !CanFollow(play)) return false;
    const auto& view = fullSyncCutsceneView;
    if (!view.sender || !clients.contains(view.sender) || !clients.at(view.sender).online ||
        clients.at(view.sender).teamId != CVarGetString(CVAR_REMOTE_ANCHOR("TeamId"), "default") ||
        view.scene != play->sceneNum || view.room != play->roomCtx.curRoom.num ||
        view.layer != gSaveContext.sceneLayer || view.age != gSaveContext.linkAge ||
        view.seed != PrepClientState().at("seed").get<u32>() ||
        std::chrono::steady_clock::now() - view.received >= std::chrono::seconds(2)) return false;
    eye = view.eye; at = view.at; up = view.up; fov = view.fov;
    return true;
}
bool Anchor::FullSyncCutsceneBlockInput(PlayState* play, bool cancel) {
    Vec3f eye, at, up;
    f32 fov;
    if (!FullSyncCutsceneGetView(play, eye, at, up, fov)) return false;
    if (cancel) {
        fullSyncCutsceneDismissed[fullSyncCutsceneView.sender] = fullSyncCutsceneView.serial;
        fullSyncCutsceneView = {};
        return true; // Consume B on the dismissal frame rather than swinging a sword.
    }
    return true;
}
extern "C" void FullSyncCutscene_Tick(PlayState* play) {
    if (Anchor::Instance) Anchor::Instance->TickFullSyncCutscene(play);
}
extern "C" int FullSyncCutscene_BlockInput(PlayState* play, int cancel) {
    return Anchor::Instance && Anchor::Instance->FullSyncCutsceneBlockInput(play, cancel != 0);
}
extern "C" int FullSyncCutscene_GetView(PlayState* play, Vec3f* eye, Vec3f* at, Vec3f* up, f32* fov) {
    return Anchor::Instance && eye && at && up && fov &&
           Anchor::Instance->FullSyncCutsceneGetView(play, *eye, *at, *up, *fov);
}
