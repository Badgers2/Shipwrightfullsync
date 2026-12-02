#pragma once

#include "z64.h"

#ifdef __cplusplus
extern "C" {
#endif

// Explicit, pointer-free snapshot. Phase IDs are stable wire values;
// never send action-function pointers, animation assets or collider pointers.
typedef struct {
    s16 phase;
    s16 health;
    s16 actionState;
    s16 framesUntilNextAction;
    s16 timer;
    s16 patienceTimer;
    s16 invincibilityFrames;
    s16 eyeClosedTimer;
    s16 sfxFaintTimer;
    s16 visualState;
    s16 eyeState;
    s16 eyeLidBottomRotX;
    s16 eyeLidTopRotX;
    s16 eyeIrisRotX;
    s16 eyeIrisRotY;
    s16 spawnGohmasActionTimer;
    s16 childrenGohmaState[3];
    s16 tailLimbsScaleTimers[4];
    s16 worldRot[3];
    s16 shapeRot[3];
    s16 joints[258];
    f32 position[3];
    f32 speedXZ;
    f32 velocityY;
    f32 gravity;
    f32 animationFrame;
    f32 animationSpeed;
    f32 currentAnimFrameCount;
    f32 eyeIrisScaleX;
    f32 eyeIrisScaleY;
    f32 tailLimbsScale[4];
    f32 mainEnvColor[3];
    f32 eyeEnvColor[3];
} FullSyncGohmaState;

typedef struct {
    s16 phase;
    s16 health;
    s16 gomaType;
    s16 hatchState;
    s16 eggTimer;
    s16 hurtTimer;
    s16 visualState;
    s16 invincibilityTimer;
    s16 actionTimer;
    s16 stunTimer;
    s16 eyePitch;
    s16 eyeYaw;
    s16 slopePitch;
    s16 slopeRoll;
    s16 worldRot[3];
    s16 shapeRot[3];
    s16 joints[72];
    f32 position[3];
    f32 scale[3];
    f32 speedXZ;
    f32 velocityY;
    f32 gravity;
    f32 animationFrame;
    f32 animationSpeed;
    f32 eggScale;
    f32 eggPitch;
    f32 eggSquishAngle;
    f32 eggSquishAccel;
    f32 eggSquishAmount;
    f32 eggYOffset;
    f32 eyeEnvColor[3];
    f32 shieldKnockback[3];
} FullSyncLarvaState;

enum { FULLSYNC_LOCAL = 0, FULLSYNC_OWNER = 1, FULLSYNC_REPLICA = 2 };

int FullSyncGohma_Role(PlayState* play);
Actor* FullSyncGohma_Target(PlayState* play, Actor* source);
f32 FullSyncGohma_TargetDistance(PlayState* play, Actor* source);
void FullSyncGohma_Publish(PlayState* play, const FullSyncGohmaState* state);
int FullSyncGohma_Read(PlayState* play, FullSyncGohmaState* state);
void FullSyncGohma_SendHit(PlayState* play, u32 flags);
int FullSyncGohma_PopHit(PlayState* play, u32* flags);
void FullSyncLarva_Publish(PlayState* play, int child, const FullSyncLarvaState* state);
int FullSyncLarva_Read(PlayState* play, int child, FullSyncLarvaState* state);
void FullSyncLarva_SendHit(PlayState* play, int child, u32 flags);
int FullSyncLarva_PopHit(PlayState* play, int child, u32* flags);

#ifdef __cplusplus
}
#endif
