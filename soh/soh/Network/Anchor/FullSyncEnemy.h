#pragma once
#include "z64.h"
#include "FullSyncGohma.h"

#ifdef __cplusplus
extern "C" {
#endif

// Reusable, pointer-free ordinary enemy pose/health/hitbox snapshot.
// Each actor adapter owns its phase and custom field meanings.
enum { FULLSYNC_ENEMY_REMOVED = 255 };
typedef struct {
    s16 phase;
    s16 health;
    s16 params;
    s16 animation;
    u8 mode;
    u8 limbCount;
    u8 elementCount;
    u8 at;
    u8 ac;
    u8 oc;
    u8 hard;
    u8 baseEnabled; // native enable bits, independent of this frame's registration
    u8 colType;
    u8 attention;
    u8 hostile;
    u8 drawUnculled;
    u8 colorTimer;
    u16 colorParams;
    u8 dropFlag;
    u8 bumpMask;
    u8 touchMask;
    u8 ocMask;
    s16 worldRot[3];
    s16 shapeRot[3];
    s16 joints[192];
    s16 upperJoints[192]; // optional second animation layer
    s16 spheres[32];
    // Up to six native cylinders: registration, flags, effects and dimensions.
    s16 cylinders[72];
    s16 custom[24];
    f32 position[3];
    f32 focus[3];
    f32 scale[3];
    f32 velocity[3];
    f32 speed;
    f32 gravity;
    f32 yOffset;
    f32 startFrame;
    f32 endFrame;
    f32 frame;
    f32 playSpeed;
    f32 customFloat[12];
    u32 bombSender;
    u32 bombRequest;
    u8 polygonFlags; // bit 0 attack quad, bit 1 armor triangles registered
    f32 polygonVertices[39]; // quad (4) followed by armor triangles (3x3)
} FullSyncEnemyState;

typedef struct {
    u32 flags;
    int element;
} FullSyncEnemyHit;

typedef struct {
    Vec3f position;
    u32 sender;
    u32 request;
} FullSyncEnemyBomb;

int FullSyncEnemy_Role(PlayState* play, Actor* actor);
Actor* FullSyncEnemy_Target(PlayState* play, Actor* actor);
void FullSyncEnemy_UpdateTarget(PlayState* play, Actor* actor);
int FullSyncEnemy_Capture(PlayState* play, Actor* actor, SkelAnime* skel, ColliderJntSph* collider,
                          FullSyncEnemyState* state);
void FullSyncEnemy_Publish(PlayState* play, Actor* actor, const FullSyncEnemyState* state);
int FullSyncEnemy_Read(PlayState* play, Actor* actor, FullSyncEnemyState* state);
int FullSyncEnemy_Apply(PlayState* play, Actor* actor, SkelAnime* skel, ColliderJntSph* collider,
                        const FullSyncEnemyState* state, AnimationHeader* animation);
void FullSyncEnemy_ForwardCollisions(PlayState* play, Actor* actor, ColliderJntSph* collider);
void FullSyncEnemy_RegisterColliders(PlayState* play, ColliderJntSph* collider, const FullSyncEnemyState* state);
int FullSyncEnemy_InjectHit(PlayState* play, Actor* actor, ColliderJntSph* collider, ColliderInfo* synthetic);
void FullSyncEnemy_ClearInjectedHit(ColliderJntSph* collider, ColliderInfo* synthetic);
int FullSyncEnemy_CaptureCylinder(PlayState* play, Actor* actor, SkelAnime* skel, ColliderCylinder* cylinder,
                                  FullSyncEnemyState* state);
int FullSyncEnemy_ApplyCylinder(PlayState* play, Actor* actor, SkelAnime* skel, ColliderCylinder* cylinder,
                                const FullSyncEnemyState* state, AnimationHeader* animation);
void FullSyncEnemy_CaptureExtraCylinder(PlayState* play, ColliderCylinder* cylinder, FullSyncEnemyState* state, int slot);
void FullSyncEnemy_ApplyExtraCylinder(PlayState* play, ColliderCylinder* cylinder, const FullSyncEnemyState* state, int slot);
void FullSyncEnemy_ForwardCylinder(PlayState* play, Actor* actor, ColliderCylinder* cylinder, int element);
int FullSyncEnemy_InjectCylinder(PlayState* play, Actor* actor, ColliderCylinder* cylinder, ColliderInfo* synthetic);
void FullSyncEnemy_ClearCylinder(ColliderCylinder* cylinder, ColliderInfo* synthetic);
int FullSyncEnemy_InjectMulti(PlayState* play, Actor* actor, ColliderJntSph* spheres, ColliderCylinder* body,
                              ColliderCylinder* tail, ColliderInfo* synthetic);
int FullSyncEnemy_InjectCylinderPointers(PlayState* play, Actor* actor, ColliderCylinder** cylinders, int count,
                                         ColliderInfo* synthetic);
int FullSyncEnemy_InjectCylinderArray(PlayState* play, Actor* actor, ColliderCylinder* cylinders, int count,
                                      ColliderInfo* synthetic);
void FullSyncEnemy_SendContact(PlayState* play, Actor* actor, int bounced);
void FullSyncEnemy_CapturePolygons(PlayState* play, ColliderQuad* attack, ColliderTris* armor,
                                   FullSyncEnemyState* state);
void FullSyncEnemy_ApplyPolygons(PlayState* play, ColliderQuad* attack, ColliderTris* armor,
                                 const FullSyncEnemyState* state);
void FullSyncEnemy_ForwardQuad(PlayState* play, Actor* actor, ColliderQuad* attack);
void FullSyncEnemy_ForwardArmor(PlayState* play, Actor* actor, ColliderTris* armor);
int FullSyncEnemy_InjectArmored(PlayState* play, Actor* actor, ColliderJntSph* body, ColliderTris* armor,
                                ColliderInfo* synthetic);
void FullSyncEnemy_ClearArmor(ColliderTris* armor, ColliderInfo* synthetic);
u32 FullSyncEnemy_SendBomb(PlayState* play, Actor* actor, const Vec3f* position);
int FullSyncEnemy_PopBomb(PlayState* play, Actor* actor, FullSyncEnemyBomb* bomb);
int FullSyncEnemy_BombAccepted(PlayState* play, Actor* actor, const FullSyncEnemyState* state, u32 request);
int FullSyncEnemy_PopContact(PlayState* play, Actor* actor);

#ifdef __cplusplus
}
#endif
