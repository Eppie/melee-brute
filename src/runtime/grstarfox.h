#ifndef MELEE_GR_STARFOX_H
#define MELEE_GR_STARFOX_H

#include <math.h>
#include "lb/lbspdisplay.h"

static inline void Ground_StartMapAnim(Ground_GObj* gobj)
{
    Ground* gp = GET_GROUND(gobj);
    grAnime_801C8138(gobj, gp->map_id, 0);
}

static inline void Ground_ClearStarFoxArwingGObjs(Ground* gp)
{
    gp->gv.starfox.article_gobjs[3] = NULL;
    gp->gv.starfox.article_gobjs[2] = NULL;
    gp->gv.starfox.article_gobjs[1] = NULL;
    gp->gv.starfox.article_gobjs[0] = NULL;
}

static inline void Ground_AnimateStarFoxArwing(Ground_GObj* gobj)
{
    grAnime_801C7FF8(gobj, 0, 7, 1, 0.0F, 1.0F);
    grAnime_801C8098(gobj, 2, 7, 3, 0.0F, 1.0F);
}

static inline void Ground_AnimateStarFoxArwingWithBackground(Ground_GObj* gobj)
{
    grAnime_801C7FF8(gobj, 7, 7, 0, 0.0F, 1.0F);
    grAnime_801C7FF8(gobj, 8, 7, 0, 0.0F, 1.0F);
    grAnime_801C8098(gobj, 2, 7, 3, 0.0F, 1.0F);
}

static inline void Ground_LinkStarFoxArwing(Ground* gp, HSD_GObj* linked_gobj)
{
    gp->gv.starfox.linked_gobj = linked_gobj;
    if (linked_gobj != NULL) {
        Ground* linked_gp = GET_GROUND(gp->gv.starfox.linked_gobj);
        if (linked_gp != NULL) {
            linked_gp->gv.starfox.arwing_slot = gp->gv.starfox.arwing_slot;
        }
    }
}

static inline void Ground_DisableStarFoxArwingGObjs(Ground* gp)
{
    gp->gv.starfox.article_gobjs[0] = (HSD_GObj*) -1;
    gp->gv.starfox.article_gobjs[1] = (HSD_GObj*) -1;
}

static inline void Ground_ResetStarFoxArwingState(Ground* gp)
{
    gp->gv.starfox.xC4.flags.b0 = false;
    gp->gv.starfox.xD4 = 0;
    gp->gv.starfox.xF0 = 0;
    gp->gv.starfox.xF4 = 0;
}

static inline void Ground_AttachStarFoxArwingModel(Ground_GObj* gobj,
                                                   Ground* gp,
                                                   Ground_GObj* arwing_gobj,
                                                   int joint_id)
{
    lb_8000C2F8(Ground_801C3FA4(gobj, 0),
                Ground_801C3FA4(arwing_gobj, joint_id));
    gp->gv.starfox.linked_gobj = NULL;
}

static inline void Ground_UpdateStarFoxArwingVisibility(Ground* gp,
                                                        HSD_JObj* jobj,
                                                        f32 depth_limit)
{
    f32 angle = ABS(gp->gv.arwing.xE0.z);
    if (angle < depth_limit) {
        gp->gv.arwing.xE0.z = 0.0F;
        while (gp->gv.arwing.xDC < -M_PI) {
            gp->gv.arwing.xDC += M_TAU;
        }
        while (gp->gv.arwing.xDC > M_PI) {
            gp->gv.arwing.xDC -= M_TAU;
        }
        if (ABS(gp->gv.arwing.xDC) < 1.0471976F) {
            HSD_JObjClearFlagsAll(jobj, JOBJ_HIDDEN);
        } else {
            HSD_JObjSetFlagsAll(jobj, JOBJ_HIDDEN);
        }
    } else {
        HSD_JObjSetFlagsAll(jobj, JOBJ_HIDDEN);
    }
    HSD_JObjSetTranslate(jobj, &gp->gv.arwing.xE0);
}

static inline void
Ground_UpdateStarFoxSequence(Ground_GObj* gobj, Ground* gp,
                             int sequence_gobj_id,
                             Ground_GObj* (*create_gobj)(int) )
{

    if (Ground_801C2BA4(sequence_gobj_id) == NULL) {
        if (grCorneria_801E2598(gp->gv.starfox.xC4.word,
                                gp->gv.starfox.arwing_slot))
        {
            if ((gp->gv.starfox.xCC--) < 0) {
                Ground_GObj* sequence_gobj = create_gobj(sequence_gobj_id);
                grCorneria_801E2738(
                    sequence_gobj, &GET_GROUND(sequence_gobj)->gv,
                    gp->gv.starfox.xC4.word, gp->gv.starfox.arwing_slot);
                gp->gv.starfox.arwing_slot++;
                gp->gv.starfox.xCC = 0;
            }
        } else if ((gp->gv.starfox.xCC--) < 0) {
            Ground_801C4A08(gobj);
        }
    }
}

static inline void Ground_ClampSymmetric(f32 value, f32 limit, f32* out)
{
    if (value > limit) {
        *out = limit;
    } else {
        limit = -limit;
        if (value < limit) {
            *out = limit;
        }
    }
}

static inline void Ground_WrapAngle(f32* angle)
{
    if (*angle > M_TAU) {
        *angle -= M_TAU;
    } else if (*angle < -M_TAU) {
        *angle += M_TAU;
    }
}

#define ZRANDI(n) ((n) != 0 ? HSD_Randi(n) : 0)

#endif
