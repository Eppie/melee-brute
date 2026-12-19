#ifndef __GALE01_1D5238
#define __GALE01_1D5238

#include <placeholder.h>
#include <platform.h>

#include "gr/types.h"

#include "mp/forward.h"

/* 1D7700 */ static void fn_801D7700(Ground* gp, s32, CollData*, s32,
                                     mpLib_GroundEnum arg4, float);
/* 1D7E60 */ static void fn_801D7E60(Ground* gp, s32, CollData*, s32,
                                     mpLib_GroundEnum arg4, float);
/* 1D8134 */ static int fn_801D8134(HSD_GObj* arg0, HSD_GObj* arg1);
/* 1D8444 */ static DynamicsDesc* grKongo_801D8444(enum_t);

extern S16Vec3 grKg_803E16E0[6];
extern StageCallbacks grKg_803E1704[12];

#include "runtime/stage_params.h"

#define grKg_804D6980 ((const MslDatKongoParams*) stage_info.yakumono_param)

#endif
