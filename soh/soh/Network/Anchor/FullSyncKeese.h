#pragma once
#include "z64.h"

#ifdef __cplusplus
extern "C" {
#endif

// Map-spawned actors use room-local list index plus scene layer, never pointers.
// Dynamic actors require an explicit spawn protocol and are currently local.
typedef struct {
    s16 phase;
    s16 health;
    s16 params;
    s16 auraType;
    s16 onFire;
    s16 timer;
    s16 targetPitch;
    u16 colorFilterParams;
    u8 colorFilterTimer;
    u8 naviEnemyId;
    s16 touchEffect;
    s16 attention;
    s16 worldRot[3];
    s16 shapeRot[3];
    s16 joints[84];
    f32 position[3];
    f32 scale[3];
    f32 speedXZ;
    f32 velocityY;
    f32 gravity;
    f32 maxAltitude;
    f32 animationFrame;
    f32 animationSpeed;
} FullSyncKeeseState;

u32 FullSyncMapActor_Id(PlayState* play, Actor* actor);
int FullSyncKeese_Role(PlayState* play, Actor* actor);
Actor* FullSyncKeese_Target(PlayState* play, Actor* actor);
void FullSyncKeese_Publish(PlayState* play, Actor* actor, const FullSyncKeeseState* state);
int FullSyncKeese_Read(PlayState* play, Actor* actor, FullSyncKeeseState* state);
void FullSyncKeese_SendHit(PlayState* play, Actor* actor, u32 flags);
int FullSyncKeese_PopHit(PlayState* play, Actor* actor, u32* flags);
void FullSyncKeese_SendContact(PlayState* play, Actor* actor);
int FullSyncKeese_PopContact(PlayState* play, Actor* actor);

#ifdef __cplusplus
}
#endif
