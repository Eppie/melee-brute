#ifndef MSL_CORE_RUNTIME_STAGE_PARAMS_H
#define MSL_CORE_RUNTIME_STAGE_PARAMS_H

#include "lb/forward.h"
#include <platform.h>

// The same stage-specific declarations drive both DAT layout extraction
// and the source callbacks that consume the immutable yakumono_param.

typedef struct MslDatOldYoshiParams {
    s16 x0;
    s16 x2;
    float x4;
    float x8;
    float xC;
    s16 x10;
    s16 x12;
    s16 x14;
    s16 x16;
    s16 x18;
} MslDatOldYoshiParams;

typedef struct MslDatOldKongoParams {
    s16 x0;
    s16 x2;
    f32 x4;
    f32 x8;
    f32 xC;
    f32 x10;
    f32 x14;
    f32 x18;
    f32 x1C;
    f32 x20;
    f32 x24;
    f32 x28;
    s16 x2C;
    s16 x2E;
    s16 x30;
    s16 x32;
    s16 x34;
    s16 x36;
    s16 x38;
    s16 x3A;
    s32 x3C;
    s32 x40;
    f32 x44;
    f32 x48;
    s32 x4C;
    s32 x50;
    s32 x54;
    s32 x58;
    s32 x5C;
    s32 x60;
    s32 x64;
    s32 x68;
    union ColorOverlay_x8_t* x6C;
} MslDatOldKongoParams;

typedef struct MslDatFoursideParams {
    /* 00 */ int heli_wait;
    /* 04 */ int heli_wait_add;
    /* 08 */ int heli_stay_time;
    /* 0C */ int crane_wait;
    /* 10 */ int crane_wait_add;
    /* 14 */ int crane_iron_wait;
    /* 18 */ int crane_iron_wait_add;
    /* 1C */ float crane_iron_up_min;
    /* 20 */ float crane_iron_up_max;
    /* 24 */ float crane_iron_down_min;
    /* 28 */ float crane_iron_down_max;
    /* 2C */ float crane_iron_spd;
    /* 30 */ float crane_iron_stop_acl;
    /* 34 */ int ufo_wait;
    /* 38 */ float ufo_cs_offs;
    /* 3C */ int ufo_stay_time;
    /* 40 */ int ufo_stay_time_add;
    /* 44 */ u16 ufo_challenge;
    /* 46 */ u16 x46;
    /* 48 */ u16 x48;
} MslDatFoursideParams;

typedef struct MslDatRainbowParams {
    f32 x0;
    f32 x4;
    f32 x8;
    s32 x0C;
    s32 x10;
    s32 x14;
    s32 x18;
    s32 x1C;
    s32 x20;
    s32 x24;
    s32 x28;
    f32 x2C;
    f32 x30;
    f32 x34;
    f32 x38;
    s32 x3C;
    s32 x40;
    s32 x44;
} MslDatRainbowParams;

typedef struct YorsterParams {
    f32 x00;
    f32 x04;
    f32 x08;
    f32 x0C;
    s32 x10;
    s32 x14;
    s32 x18;
    s32 x1C;
} YorsterParams;

typedef struct MslDatOnettParams {
    /* 0x00 */ f32 awning_initial;
    /* 0x04 */ f32 max_velocity;
    /* 0x08 */ f32 vel_threshold;
    /* 0x0C */ f32 pos_threshold;
    /* 0x10 */ f32 damping;
    /* 0x14 */ f32 spring_force;
    /* 0x18 */ f32 spring_constant;
    /* 0x1C */ f32 max_displacement;
    /* 0x20 */ f32 awning_delta;
    /* 0x24 */ f32 x24;
    /* 0x28 */ f32 x28;
    /* 0x2C */ f32 x2C;
    /* 0x30 */ f32 x30;
    /* 0x34 */ f32 x34;
    /* 0x38 */ f32 x38;
    /* 0x3C */ f32 x3C;
    /* 0x40 */ f32 x40;
    /* 0x44 */ f32 x44;
    /* 0x48 */ f32 x48;
    /* 0x4C */ f32 x4C;
    /* 0x50 */ f32 x50;
    /* 0x54 */ f32 x54;
    /* 0x58 */ f32 x58;
    /* 0x5C */ f32 x5C;
    /* 0x60 */ f32 x60;
    /* 0x64 */ f32 x64;
} MslDatOnettParams;

typedef struct {
    f32 unk0;
    f32 unk4;
    f32 unk8;
    f32 unkC;
    f32 unk10;
    s16 unk14;
    s16 unk16;
    u16 unk18;
    s16 unk1A;
    s16 unk1C;
    s16 unk1E;
    f32 unk20;
    f32 unk24;
    f32 unk28;
    Vec3 unk2C[2];
    f32 unk44;
    f32 unk48;
    f32 unk4C;
    f32 unk50;
} grInishie1_stuff;

typedef struct grZe_AcidLevelEntry {
    /* +0 */ s16 x0_base;
    /* +2 */ s16 x2_delay_min;
    /* +4 */ s16 x4_delay_max;
    /* +6 */ s16 x6_level;
} grZe_AcidLevelEntry;

typedef struct grZe_YakumonoParam {
    /* 0x00 */ f32 x00;
    /* 0x04 */ f32 x04;
    /* 0x08 */ f32 x08;
    /* 0x0C */ f32 x0C;
    /* 0x10 */ s32 x10;
    /* 0x14 */ u8 pad_14[0x2C - 0x14];
    /* 0x2C */ lbColl_80008D30_arg1* hazard;
    /* 0x30 */ f32 x30;
    /* 0x34 */ f32 x34;
    /* 0x38 */ f32 x38;
    /* 0x3C */ f32 x3C;
    /* 0x40 */ f32 x40;
    /* 0x44 */ f32 x44;
    /* 0x48 */ f32 x48;
    /* 0x4C */ f32 x4C;
    /* 0x50 */ f32 x50;
    /* 0x54 */ f32 x54;
    /* 0x58 */ f32 x58;
    /* 0x5C */ f32 x5C;
    /* 0x60 */ f32 x60;
    /* 0x64 */ f32 x64;
    /* 0x68 */ f32 x68;
    /* 0x6C */ f32 x6C;
    /* 0x70 */ f32 x70;
    /* 0x74 */ f32 x74;
    /* 0x78 */ f32 x78;
    /* 0x7C */ f32 x7C;
    /* 0x80 */ f32 x80;
    /* 0x84 */ f32 x84;
    /* 0x88 */ f32 x88;
    /* 0x8C */ f32 x8C;
    /* 0x90 */ f32 x90;
    /* 0x94 */ f32 x94;
    /* 0x98 */ f32 x98;
    /* 0x9C */ f32 x9C;
    /* 0xA0 */ grZe_AcidLevelEntry xA0_entries[30];
} grZe_YakumonoParam;

typedef struct grCastleParams_Entry {
    /* 0x00 */ s16 x0;
    /* 0x02 */ u8 pad_x2[2];
    /* 0x04 */ f32 x4;
    /* 0x08 */ Vec3 rot;
} grCastleParams_Entry;

typedef struct grCastleParams {
    /* 0x000 */ s16 x0;
    /* 0x002 */ s16 x2;
    /* 0x004 */ s16 x4;
    /* 0x006 */ s16 x6;
    /* 0x008 */ s16 x8;
    /* 0x00A */ s16 xA;
    /* 0x00C */ s16 xC;
    /* 0x00E */ s16 xE;
    /* 0x010 */ f32 x10;
    /* 0x014 */ f32 x14;
    /* 0x018 */ f32 x18;
    /* 0x01C */ u8 pad_x1C[4];
    /* 0x020 */ f32 x20;
    /* 0x024 */ f32 x24;
    /* 0x028 */ f32 x28;
    /* 0x02C */ f32 x2C;
    /* 0x030 */ f32 x30;
    /* 0x034 */ f32 x34;
    /* 0x038 */ f32 x38;
    /* 0x03C */ f32 x3C;
    /* 0x040 */ s16 x40;
    /* 0x042 */ s16 x42;
    /* 0x044 */ s16 x44;
    /* 0x046 */ u8 pad_x46[2];
    /* 0x048 */ f32 x48;
    /* 0x04C */ f32 x4C;
    /* 0x050 */ f32 x50;
    /* 0x054 */ s16 x54;
    /* 0x056 */ u8 pad_x56[2];
    /* 0x058 */ s16 x58;
    /* 0x05A */ u8 pad_x5A[2];
    /* 0x05C */ grCastleParams_Entry entries[9];
    /* 0x110 */ f32 x110;
    /* 0x114 */ union ColorOverlay_x8_t* x114;
    /* 0x118 */ f32 x118;
    /* 0x11C */ f32 x11C;
    /* 0x120 */ f32 x120;
    /* 0x124 */ f32 x124;
    /* 0x128 */ u8 pad_x128[4];
    /* 0x12C */ s16 x12C[4];
    /* 0x134 */ f32 x134;
    /* 0x138 */ f32 x138;
    /* 0x13C */ f32 x13C;
    /* 0x140 */ f32 x140;
} grCastleParams;

// The initial pointer is to a 20-byte descriptor used by enemies and
// stage projectiles. itarwinglaser.c reads the velocity at offset 4.
typedef struct MslDatStageItemPhysics {
    s32 threshold;
    f32 x4_throw_speed_mul;
    f32 x8;
    f32 xC;
    s32 x10;
} MslDatStageItemPhysics;

typedef struct ArwingLaserAttr {
    MslDatStageItemPhysics* x0;
    f32 x4;
    f32 x8;
} ArwingLaserAttr;

typedef struct MslDatKlapAttrs {
    MslDatStageItemPhysics* x0;
} MslDatKlapAttrs;

typedef struct MslDatFlatZoneParams {
    s32 unk0;
    s32 unk4;
    s32 unk8;
    s32 unkC;
    s32 unk10;
    s32 unk14;
    s32 unk18;
    s32 unk1C;
    s32 unk20;
    f32 unk24;
    f32 unk28;
    s32 unk2C;
    s32 unk30;
    s32 unk34;
    f32 unk38;
    s32 unk3C;
} MslDatFlatZoneParams;

typedef struct grGb_StageAttr {
    /* 0x00 */ s16 moon_fall_wait_a;
    /* 0x02 */ s16 moon_fall_wait_b;
    /* 0x04 */ f32 floatfloor_landing_rate;
    /* 0x08 */ f32 floatfloor_slant_mul;
    /* 0x0C */ f32 floatfloor_slant_add;
    /* 0x10 */ f32 floatfloor_slant_limit;
    /* 0x14 */ f32 floatfloor_slant_rate;
    /* 0x18 */ f32 floatfloor_slant_reb_rate;
    /* 0x1C */ f32 floatfloor_slide_mul;
    /* 0x20 */ f32 floatfloor_slide_add;
    /* 0x24 */ f32 floatfloor_slide_limit;
    /* 0x28 */ f32 floatfloor_slide_rate;
    /* 0x2C */ f32 floatfloor_slide_reb_rate;
    /* 0x30 */ f32 floatfloor_down_mul;
    /* 0x34 */ f32 floatfloor_down_add;
    /* 0x38 */ f32 floatfloor_down_limit;
    /* 0x3C */ f32 floatfloor_down_up_rate;
    /* 0x40 */ f32 floatfloor_down_down_rate;
    /* 0x44 */ s16 kame_wait_frame_a;
    /* 0x46 */ s16 kame_wait_frame_b;
    /* 0x48 */ s16 kame_rebirth_frame_a;
    /* 0x4A */ s16 kame_rebirth_frame_b;
    /* 0x4C */ f32 kame_x;
    /* 0x50 */ f32 kame_y;
    /* 0x54 */ f32 kame_x_offset_init;
    /* 0x58 */ f32 kame_x_lr_offset_a;
    /* 0x5C */ f32 kame_x_lr_offset_b;
    /* 0x60 */ f32 kame_x_fb_offset_a;
    /* 0x64 */ f32 kame_x_fb_offset_b;
    /* 0x68 */ f32 kame_scale;
    /* 0x6C */ f32 kame_ud_scale;
    /* 0x70 */ s16 kame_dir_prob[4];
    /* 0x78 */ f32 kame_item_prob;
    /* 0x7C */ struct {
        s16 kind;
        s16 weight;
    } items[10];
} grGb_StageAttr;

typedef struct grInishie2_params {
    s16 unk0;
    s16 unk2;
    s16 unk4;
    s16 unk6;
    s16 unk8;
    s16 unkA;
    s16 unkC;
    s16 unkE;
    s16 unk10[2];
    Vec3 unk14[2];
    f32 unk2C;
    Vec3 unk30[2];
    s16 unk48;
    s16 unk4A;
} grInishie2_params;

typedef struct MslDatGreenGreensParams {
    int x0_blockTimerMin;
    int x4_blockTimerMax;
    int x8_blockBombChance;
    int xC;
    int x10;
    int x14;
    int x18;
    int x1C;
    int x20;
    int x24;
    int x28;
    float x2C;
    float x30;
    int x34_windTimerMin;
    int x38_windTimerMax;
    float x3C_windSpeed;
    float x40_left;
    float x44_right;
    float x48_top;
    float x4C_bottom;
    float x50;
    float x54;
    float x58;
    int x5C;
    int x60;
    int x64;
    int x68;
    float x6C;
    float x70;
    float x74;
    float x78;
} MslDatGreenGreensParams;

typedef struct MslDatKongoParams {
    f32 unk0;
    f32 unk4;
    f32 unk8;
    f32 unkC;
    f32 unk10;
    f32 unk14;
    f32 unk18;
    f32 unk1C;
    f32 unk20;
    f32 unk24;
    f32 unk28;
    f32 unk2C;
    f32 unk30;
    f32 unk34;
    f32 unk38;
    f32 unk3C;
    f32 unk40;
    s16 unk44;
    s16 unk46;
    s16 unk48;
    s16 unk4A;
    s16 unk4C;
    s16 unk4E;
    s16 unk50;
    s16 unk52;
    f32 unk54;
    f32 unk58;
    f32 unk5C;
    f32 unk60;
    s32 unk64;
    s32 unk68;
    f32 unk6C;
    f32 unk70;
    f32 unk74;
    f32 unk78;
    f32 unk7C;
    f32 unk80;
    union ColorOverlay_x8_t* unk84;
    f32 unk88;
    f32 unk8C;
    f32 unk90;
    f32 unk94;
    f32 unk98;
    f32 unk9C;
    f32 unkA0;
    f32 unkA4;
    f32 unkA8;
    f32 unkAC;
    f32 unkB0;
    f32 unkB4;
    f32 unkB8;
} MslDatKongoParams;

#endif
