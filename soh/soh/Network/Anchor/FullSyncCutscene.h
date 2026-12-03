#pragma once
#include "z64.h"

#ifdef __cplusplus
extern "C" {
#endif
// Render-only cutscene following: never run another client's script, warp
// the local player, copy a script pointer, or change the local save's age.
int FullSyncCutscene_BlockInput(PlayState* play, int cancel);
void FullSyncCutscene_Tick(PlayState* play);
int FullSyncCutscene_GetView(PlayState* play, Vec3f* eye, Vec3f* at, Vec3f* up, f32* fov);
#ifdef __cplusplus
}
#endif
