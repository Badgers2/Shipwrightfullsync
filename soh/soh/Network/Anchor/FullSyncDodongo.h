#pragma once
#include "z64.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    s16 phase;
    s16 health;
    s16 unk_19E;
    s16 unk_1A0;
    s16 unk_1A2;
    s16 unk_1A4;
    s16 unk_1A6;
    s16 numWallCollisions;
    s16 unk_1AA;
    s16 unk_1AC;
    s16 unk_1AE;
    s16 unk_1B0;
    s16 playerYawInRange;
    s16 playerPosInRange;
    s16 unk_1BE;
    s16 unk_1C0;
    s16 unk_1C4;
    s16 unk_1C8;
    s16 unk_1DA;
    s16 unk_1DC;
    s16 unk_1DE;
    s16 unk_1E0;
    s16 unk_1E2;
    s16 joints[192];
    s16 worldRot[3];
    s16 shapeRot[3];
    f32 position[3];
    f32 speedXZ;
    f32 velocityY;
    f32 gravity;
    f32 shapeYOffset;
    f32 animationFrame;
    f32 animationSpeed;
    f32 unk_1E4;
    f32 unk_1E8;
    f32 unk_1EC;
    f32 unk_1F8;
    f32 unk_1FC;
    f32 unk_200;
    f32 unk_204;
    f32 unk_208;
    f32 unk_20C;
    f32 colorFilterR;
    f32 colorFilterG;
    f32 colorFilterB;
    f32 colorFilterMin;
    f32 colorFilterMax;
    f32 unk_224;
    f32 unk_228;
    f32 unk_23C;
    f32 unk_240;
    f32 unk_244;
    f32 unk_25C[50];
    f32 unk_324[50];
    f32 vec[3];
    f32 mouthPos[3];
    f32 firePos[3];
} FullSyncDodongoState;

typedef struct {
    int limb;
    u32 flags;
} FullSyncDodongoHit;

int FullSyncDodongo_Role(PlayState* play);
Actor* FullSyncDodongo_Target(PlayState* play, Actor* source);
void FullSyncDodongo_Publish(PlayState* play, const FullSyncDodongoState* state);
int FullSyncDodongo_Read(PlayState* play, FullSyncDodongoState* state);
void FullSyncDodongo_SendHit(PlayState* play, int limb, u32 flags);
int FullSyncDodongo_PopHit(PlayState* play, FullSyncDodongoHit* hit);
void FullSyncDodongo_SendBomb(PlayState* play, const Vec3f* position);
int FullSyncDodongo_PopBomb(PlayState* play, Vec3f* position);

#ifdef __cplusplus
}
#endif
