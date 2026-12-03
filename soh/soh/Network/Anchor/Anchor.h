#pragma once

#ifdef __cplusplus

#include "soh/Network/Network.h"
#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/window/gui/GuiWindow.h>
#include <spdlog/spdlog.h>
#include <queue>
#include <mutex>
#include <vector>
#include <chrono>

extern "C" {
#include "variables.h"
#include "z64.h"
#include "FullSyncGohma.h"
#include "FullSyncDodongo.h"
#include "FullSyncKeese.h"
#include "FullSyncEnemy.h"
}

void DummyPlayer_Init(Actor* actor, PlayState* play);
void DummyPlayer_Update(Actor* actor, PlayState* play);
void DummyPlayer_Draw(Actor* actor, PlayState* play);
void DummyPlayer_Destroy(Actor* actor, PlayState* play);

typedef struct {
    uint32_t clientId;
    std::string name;
    Color_RGB8 color;
    std::string clientVersion;
    std::string teamId;
    bool online;
    bool self;
    uint32_t seed;
    bool isSaveLoaded;
    bool isGameComplete;
    bool fullSync = false;
    uint32_t fullSyncPoseAge = 1000;
    s16 sceneNum;
    s8 curRoomNum;
    s32 entranceIndex;

    // Only available in PLAYER_UPDATE packets
    s32 linkAge;
    PosRot posRot;
    Vec3s jointTable[24];
    u8 movementFlags;
    Vec3s prevTransl;
    Vec3s upperLimbRot;
    s8 currentBoots;
    s8 currentShield;
    s8 currentTunic;
    u32 stateFlags1;
    u32 stateFlags2;
    u8 buttonItem0;
    s8 itemAction;
    s8 heldItemAction;
    u8 modelGroup;
    s8 invincibilityTimer;
    f32 unk_85C;
    s16 unk_862;
    s8 actionVar1;
    u8 ocarinaNote;
    f32 ocarinaModulator;
    s8 ocarinaBend;

    // Ptr to the dummy player
    Player* player;
} AnchorClient;

typedef struct {
    uint32_t ownerClientId;
    u8 pvpMode;           // 0 = off, 1 = on, 2 = on with friendly fire
    u8 showLocationsMode; // 0 = none, 1 = team, 2 = all
    u8 teleportMode;      // 0 = off, 1 = team, 2 = all
    u8 syncItemsAndFlags; // 0 = off, 1 = on
} RoomState;

class Anchor : public Network {
  private:
    uint32_t spawningDummyPlayerForClientId = 0;
    bool shouldRefreshActors = false;
    bool justLoadedSave = false;
    bool isHandlingUpdateTeamState = false;
    bool isProcessingIncomingPacket = false;
    // Progression is staged for one game frame, then held across native
    // cutscenes and their scene transitions. Only the origin runs the script.
    std::vector<nlohmann::json> fullSyncCutsceneProgress;
    bool fullSyncCutsceneSnapshotPending = false;
    bool fullSyncCutsceneFlushing = false;
    bool fullSyncCutsceneHolding = false;
    int fullSyncCutsceneFile = -1;
    u32 fullSyncCutsceneSeed = 0;
    std::string fullSyncCutsceneTeam;
    int fullSyncCutsceneIdleFrames = 0;
    u32 fullSyncCutsceneSerial = 0;
    bool fullSyncCutsceneSending = false;
    int fullSyncCutsceneSendScene = -1;
    int fullSyncCutsceneSendRoom = -1;
    int fullSyncCutsceneSendLayer = -1;
    int fullSyncCutsceneSendAge = -1;
    u32 fullSyncCutsceneFrame = 0;
    struct CutsceneView {
        u32 sender = 0;
        u32 serial = 0;
        int scene = -1, room = -1, layer = -1, age = -1;
        u32 seed = 0;
        Vec3f eye{}, at{}, up{};
        f32 fov = 60.0f;
        std::chrono::steady_clock::time_point received{};
    } fullSyncCutsceneView;
    std::map<u32, u32> fullSyncCutsceneDismissed;
    bool FullSyncCutsceneEnabled();
    bool StageFullSyncCutsceneProgress(const nlohmann::json& payload);
    void HandlePacket_FullSyncCutscene(const nlohmann::json& payload);
    void ResetFullSyncCutscene();
    void ResetFullSyncCutsceneView();
    uint32_t fullSyncPollFrames = 0;
    uint32_t fullSyncLeaseAge = 1000;
    uint32_t fullSyncGohmaAge = 1000;
    int fullSyncScene = -1;
    int fullSyncRoom = -1;
    uint32_t fullSyncSeed = 0;
    FullSyncGohmaState fullSyncGohmaSnapshot{};
    std::queue<u32> fullSyncGohmaHits;
    FullSyncLarvaState fullSyncLarvae[3]{};
    uint32_t fullSyncLarvaAges[3]{1000, 1000, 1000};
    std::queue<u32> fullSyncLarvaHits[3];
    FullSyncDodongoState fullSyncDodongoSnapshot{};
    uint32_t fullSyncDodongoAge = 1000;
    std::queue<FullSyncDodongoHit> fullSyncDodongoHits;
    std::queue<Vec3f> fullSyncDodongoBombs;
    void HandlePacket_FullSyncDodongo(const nlohmann::json& payload, const std::string& kind);
    struct KeeseReplica {
        FullSyncKeeseState state{};
        uint32_t age = 1000;
        std::queue<u32> hits;
        bool contact = false;
    };
    std::map<u32, KeeseReplica> fullSyncKeese;
    void HandlePacket_FullSyncKeese(const nlohmann::json& payload, const std::string& kind);
    struct EnemyReplica {
        FullSyncEnemyState state{};
        uint32_t age = 1000;
        std::queue<FullSyncEnemyHit> hits;
        std::queue<FullSyncEnemyBomb> bombs;
        int contact = 0; // 1 = body hit, 2 = shield bounce
    };
    std::map<uint64_t, EnemyReplica> fullSyncEnemies;
    void HandlePacket_FullSyncEnemy(const nlohmann::json& payload, const std::string& kind);
    void ResetFullSyncCombat();
    void HandlePacket_FullSyncLarva(const nlohmann::json& payload, bool hit);
    void ResetFullSync();
    bool FullSyncScopeMatches(const nlohmann::json& payload);
    nlohmann::json MakeFullSyncPacket(const char* kind);
    void HandlePacket_FullSyncGohma(const nlohmann::json& payload, bool hit);
    void PollFullSyncAuthority();
    void HandlePacket_FullSyncAuthority(const nlohmann::json& payload);
    std::queue<nlohmann::json> incomingPacketQueue;
    std::mutex incomingPacketQueueMutex;
    std::queue<nlohmann::json> outgoingPacketQueue;
    std::mutex outgoingPacketQueueMutex;

    nlohmann::json PrepClientState();
    nlohmann::json PrepRoomState();
    void RegisterHooks();
    void RefreshClientActors();
    void SetDummyPlayerClientId(const Actor* actor, uint32_t clientId);

    void HandlePacket_AllClientState(nlohmann::json payload);
    void HandlePacket_ConsumeAdultTradeItem(nlohmann::json payload);
    void HandlePacket_DamagePlayer(nlohmann::json payload);
    void HandlePacket_DisableAnchor(nlohmann::json payload);
    void HandlePacket_EntranceDiscovered(nlohmann::json payload);
    void HandlePacket_GameComplete(nlohmann::json payload);
    void HandlePacket_GiveItem(nlohmann::json payload);
    void HandlePacket_OcarinaSfx(nlohmann::json payload);
    void HandlePacket_PlayerSfx(nlohmann::json payload);
    void HandlePacket_PlayerUpdate(nlohmann::json payload);
    void HandlePacket_RequestTeamState(nlohmann::json payload);
    void HandlePacket_RequestTeleport(nlohmann::json payload);
    void HandlePacket_ServerMessage(nlohmann::json payload);
    void HandlePacket_SetCheckStatus(nlohmann::json payload);
    void HandlePacket_SetFlag(nlohmann::json payload);
    void SendFullSyncTempFlag(s16 scene, s16 type, s16 flag, bool set);
    void HandlePacket_FullSyncTempFlag(const nlohmann::json& payload);
    void HandlePacket_TeleportTo(nlohmann::json payload);
    void HandlePacket_UnsetFlag(nlohmann::json payload);
    void HandlePacket_UpdateBeansCount(nlohmann::json payload);
    void HandlePacket_UpdateClientState(nlohmann::json payload);
    void HandlePacket_UpdateDungeonItems(nlohmann::json payload);
    void HandlePacket_UpdateRoomState(nlohmann::json payload);
    void HandlePacket_UpdateTeamState(nlohmann::json payload);

  public:
    uint32_t ownClientId;
    uint64_t fullSyncSceneOwner = 0;
    uint64_t fullSyncSceneEpoch = 0;
    void TickFullSyncCutscene(PlayState* play);
    bool FullSyncCutsceneBlockInput(PlayState* play, bool cancel);
    bool FullSyncCutsceneGetView(PlayState* play, Vec3f& eye, Vec3f& at, Vec3f& up, f32& fov);
    int FullSyncRole(PlayState* play);
    Actor* FullSyncTarget(PlayState* play, Actor* source);
    void PublishEnemy(PlayState* play, u32 id, s16 type, const FullSyncEnemyState& state);
    bool ReadEnemy(PlayState* play, u32 id, s16 type, FullSyncEnemyState& state);
    void SendEnemyHit(PlayState* play, u32 id, s16 type, int element, u32 flags);
    bool PopEnemyHit(PlayState* play, u32 id, s16 type, FullSyncEnemyHit& hit);
    void SendEnemyContact(PlayState* play, u32 id, s16 type, bool bounced);
    int PopEnemyContact(PlayState* play, u32 id, s16 type);
    u32 fullSyncNextBombRequest = 0;
    u32 SendEnemyBomb(PlayState* play, u32 id, s16 type, const Vec3f& position);
    bool PopEnemyBomb(PlayState* play, u32 id, s16 type, FullSyncEnemyBomb& bomb);
    bool EnemyBombAccepted(const FullSyncEnemyState& state, u32 request) const;
    void PublishKeese(PlayState* play, u32 id, const FullSyncKeeseState& state);
    bool ReadKeese(PlayState* play, u32 id, FullSyncKeeseState& state);
    void SendKeeseHit(PlayState* play, u32 id, u32 flags);
    bool PopKeeseHit(PlayState* play, u32 id, u32& flags);
    void SendKeeseContact(PlayState* play, u32 id);
    bool PopKeeseContact(PlayState* play, u32 id);
    void PublishGohma(PlayState* play, const FullSyncGohmaState& state);
    bool ReadGohma(PlayState* play, FullSyncGohmaState& state);
    void SendGohmaHit(PlayState* play, u32 flags);
    bool PopGohmaHit(PlayState* play, u32& flags);
    void PublishLarva(PlayState* play, int child, const FullSyncLarvaState& state);
    bool ReadLarva(PlayState* play, int child, FullSyncLarvaState& state);
    void SendLarvaHit(PlayState* play, int child, u32 flags);
    bool PopLarvaHit(PlayState* play, int child, u32& flags);
    void PublishDodongo(PlayState* play, const FullSyncDodongoState& state);
    bool ReadDodongo(PlayState* play, FullSyncDodongoState& state);
    void SendDodongoHit(PlayState* play, int limb, u32 flags);
    bool PopDodongoHit(PlayState* play, FullSyncDodongoHit& hit);
    void SendDodongoBomb(PlayState* play, const Vec3f& position);
    bool PopDodongoBomb(PlayState* play, Vec3f& position);
    inline static const std::string clientVersion = (char*)gGitCommitHash;

    // Packet types //
    inline static const std::string ALL_CLIENT_STATE = "ALL_CLIENT_STATE";
    inline static const std::string DAMAGE_PLAYER = "DAMAGE_PLAYER";
    inline static const std::string DISABLE_ANCHOR = "DISABLE_ANCHOR";
    inline static const std::string ENTRANCE_DISCOVERED = "ENTRANCE_DISCOVERED";
    inline static const std::string GAME_COMPLETE = "GAME_COMPLETE";
    inline static const std::string GIVE_ITEM = "GIVE_ITEM";
    inline static const std::string HANDSHAKE = "HANDSHAKE";
    inline static const std::string OCARINA_SFX = "OCARINA_SFX";
    inline static const std::string PLAYER_SFX = "PLAYER_SFX";
    inline static const std::string PLAYER_UPDATE = "PLAYER_UPDATE";
    inline static const std::string REQUEST_TEAM_STATE = "REQUEST_TEAM_STATE";
    inline static const std::string REQUEST_TELEPORT = "REQUEST_TELEPORT";
    inline static const std::string SERVER_MESSAGE = "SERVER_MESSAGE";
    inline static const std::string SET_CHECK_STATUS = "SET_CHECK_STATUS";
    inline static const std::string SET_FLAG = "SET_FLAG";
    inline static const std::string TELEPORT_TO = "TELEPORT_TO";
    inline static const std::string UNSET_FLAG = "UNSET_FLAG";
    inline static const std::string UPDATE_BEANS_COUNT = "UPDATE_BEANS_COUNT";
    inline static const std::string UPDATE_CLIENT_STATE = "UPDATE_CLIENT_STATE";
    inline static const std::string UPDATE_DUNGEON_ITEMS = "UPDATE_DUNGEON_ITEMS";
    inline static const std::string UPDATE_ROOM_STATE = "UPDATE_ROOM_STATE";
    inline static const std::string UPDATE_TEAM_STATE = "UPDATE_TEAM_STATE";

    static Anchor* Instance;
    std::map<uint32_t, AnchorClient> clients;
    RoomState roomState;

    void Enable();
    void Disable();
    void OnIncomingJson(nlohmann::json payload);
    void OnConnected();
    void OnDisconnected();
    void ProcessOutgoingPackets();
    void DrawMenu();
    void ProcessIncomingPacketQueue();
    void SendJsonToRemote(nlohmann::json packet);
    bool IsSaveLoaded();
    bool CanTeleportTo(uint32_t clientId);
    uint32_t GetDummyPlayerClientId(const Actor* actor);

    void SendPacket_ClearTeamState(std::string teamId);
    void SendPacket_DamagePlayer(u32 clientId, u8 damageEffect, u8 damage);
    void SendPacket_EntranceDiscovered(u16 entranceIndex);
    void SendPacket_GameComplete();
    void SendPacket_GiveItem(u16 modId, s16 getItemId);
    void SendPacket_Handshake();
    void SendPacket_OcarinaSfx(uint8_t note, float modulator, int8_t bend);
    void SendPacket_PlayerSfx(u16 sfxId);
    void SendPacket_PlayerUpdate();
    void SendPacket_RequestTeamState();
    void SendPacket_RequestTeleport(u32 clientId);
    void SendPacket_SetCheckStatus(RandomizerCheck rc);
    void SendPacket_SetFlag(s16 sceneNum, s16 flagType, s16 flag);
    void SendPacket_TeleportTo(u32 clientId);
    void SendPacket_UnsetFlag(s16 sceneNum, s16 flagType, s16 flag);
    void SendPacket_UpdateBeansCount();
    void SendPacket_UpdateClientState();
    void SendPacket_UpdateDungeonItems();
    void SendPacket_UpdateRoomState();
    void SendPacket_UpdateTeamState();
};

typedef enum {
    // Starting at 5 to continue from the last value in the PlayerDamageResponseType enum
    DUMMY_PLAYER_HIT_RESPONSE_STUN = 5,
    DUMMY_PLAYER_HIT_RESPONSE_FIRE,
    DUMMY_PLAYER_HIT_RESPONSE_NORMAL,
} DummyPlayerDamageResponseType;

class AnchorRoomWindow : public Ship::GuiWindow {
  public:
    using GuiWindow::GuiWindow;

    void InitElement() override{};
    void DrawElement() override;
    void Draw() override;
    void UpdateElement() override{};
};

#endif // __cplusplus
