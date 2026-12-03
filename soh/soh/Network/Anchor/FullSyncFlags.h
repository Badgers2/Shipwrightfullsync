#pragma once

// Include after GameInteractionEffect.h and Anchor.h. These checks use the
// game's own enum definitions, not protocol-specific numeric guesses.
namespace FullSyncFlags {
inline bool ValidScene(s16 scene, s16 type, s16 flag) {
    if (scene < 0 || scene >= SCENE_ID_MAX || flag < 0) return false;
    switch (type) {
        case FLAG_SCENE_SWITCH: return flag < 64;
        case FLAG_SCENE_COLLECTIBLE: return flag > 0 && flag < 64;
        case FLAG_SCENE_CLEAR:
        case FLAG_SCENE_TREASURE: return flag < 32;
        default: return false;
    }
}
inline bool IsLocal(s16 scene, s16 type, s16 flag) {
    if (type != FLAG_SCENE_SWITCH) return false;
    if (scene == SCENE_WATER_TEMPLE && flag >= 0x1C && flag <= 0x1E) return true;
    if (scene == SCENE_FOREST_TEMPLE && flag == 0x1B) return true;
    if (scene == SCENE_GANONS_TOWER_COLLAPSE_EXTERIOR && flag == 0x36) return true;
    return (scene == SCENE_GREAT_FAIRYS_FOUNTAIN_MAGIC || scene == SCENE_GREAT_FAIRYS_FOUNTAIN_SPELLS) &&
           flag == 0x38;
}
inline bool IsTransient(s16 type, s16 flag) {
    return flag >= 0x20 && (type == FLAG_SCENE_SWITCH || type == FLAG_SCENE_COLLECTIBLE);
}
}
