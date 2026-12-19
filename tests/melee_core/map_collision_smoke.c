#include "smoke_context.h"

#include "gr/ground.h"
#include "lb/lbarchive.h"
#include "mp/mpcoll.h"
#include "mp/mpisland.h"
#include "mp/mplib.h"
#include "mp/types.h"
#include "platform/files.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifdef MSL_CORE_NATIVE
// Compare consecutive moves, including visibility changes between reads,
// against the original full list walk. A dynamic floor follows the tail.
static bool msl_test_island_list(mp_UnkStruct0* cur, mp_UnkStruct0* ref,
                                 mp_UnkStruct0* suffix)
{
    while (ref != NULL) {
        if (cur == NULL || cur->x24 != ref->x24 || cur->x20 != ref->x20 ||
            memcmp(&cur->x8, &ref->x8, sizeof(Vec3)) ||
            memcmp(&cur->x14, &ref->x14, sizeof(Vec3)))
        {
            return false;
        }
        cur = cur->next;
        ref = ref->next;
    }
    return cur == suffix;
}

static bool msl_test_island_updates(void)
{
    Vec2 vertices[8] = { 0 };
    MapLine lines[9] = { 0 };
    MapJoint joints[4] = { 0 };
    MapCollData map = { .verts = vertices, .vert_count = 8,
                        .lines = lines, .line_count = 9,
                        .floor_count = 4, .ceiling_start = 4,
                        .ceiling_count = 4, .dynamic_start = 8,
                        .dynamic_count = 1, .joints = joints, .joint_count = 4 };
    struct mpIsland_80458E88_t* root = &mpIsland_80458E88;
    mp_UnkStruct0 copy[8], *floors = copy, *ceilings = copy + 4;
    mp_UnkStruct0 *hidden_floors = NULL, *hidden_ceilings = NULL;
    for (int i = 0; i < 4; ++i) {
        vertices[2 * i].x = -1;
        vertices[2 * i + 1].x = 1;
        joints[i].floor_start = i;
        joints[i].floor_count = 1;
        joints[i].vtx_start = 2 * i;
        joints[i].vtx_count = 2;
        lines[i] = (MapLine) { 2 * i, 2 * i + 1, -1, -1, -1, -1,
                               CollLine_Floor, 0 };
        lines[i + 4] = lines[i];
        lines[i + 4].hi_flags = CollLine_Ceiling;
    }
    joints[0].dynamic_start = 8;
    joints[0].dynamic_count = 1;
    lines[8] = lines[0];
    lines[8].hi_flags |= 0x10;
    mpLibLoad(&map);
    if (!root->msl_indexed) return false;
    for (int i = 0; i < 8; ++i) {
        copy[i] = i == 0 ? *root->next : i == 4 ? *root->x4 : *copy[i - 1].next;
    }
    for (int i = 0; i < 8; ++i) {
        copy[i].next = (i % 4 == 3) ? NULL : &copy[i + 1];
    }
    for (int i = 0; i < 128; ++i) {
        int id = i % 4;
        bool visible = (i & 8) == 0 || id == 1;
        mpGetGroundCollVtx()[2 * id].pos.x = i;
        mpIsland_8005B334(id, 2 * id, 2, visible);
        mpIsland_8005AE1C(&floors, &hidden_floors, 2 * id, 2, visible);
        mpIsland_8005AE1C(&ceilings, &hidden_ceilings, 2 * id, 2, visible);
        if ((i % 5 == 0 || i % 7 == 0 || i == 127) &&
            (!msl_test_island_list(msl_mp_island_floors(), floors, root->x10) ||
             !msl_test_island_list(root->x4, ceilings, NULL) ||
             !msl_test_island_list(root->x18, hidden_floors, NULL) ||
             !msl_test_island_list(root->x1C, hidden_ceilings, NULL)))
        {
            return false;
        }
    }
    if (root->x10 == NULL) return false;

    // Four overlapping floors tie. The first is skipped by the bounds.
    // Unlinking the winner during the check must expose the next one.
    for (int i = 0; i < 4; ++i) {
        mpGetGroundCollVtx()[2 * i].pos.x = -1;
        mpGetGroundCollVtx()[2 * i + 1].pos.x = 1;
    }
    mpGetGroundCollJoint()[0].bounding_min.x = 20;
    mpBoundingCheck(-1, -1, 1, 1);
    for (int i = 1; i < 4; ++i) {
        int id = -1;
        if (!mpCheckFloor(0, 1, 0, -1, 0, NULL, &id, NULL, NULL, -1, -1,
                          -1, NULL, NULL) || id != i)
        {
            fprintf(stderr, "expected floor %d, got %d\n", i, id);
            return false;
        }
        mpJointListUnlink(&mpGetGroundCollJoint()[i]);
    }
    mpUncheckBounding();
    return true;
}

static bool msl_test_all_floors(Fighter_GObj* fighter, int id)
{
    (void) fighter;
    (void) id;
    return true;
}

// The callback path must inspect each floor and cannot use the packed
// rejection. Compare against it on slips across the lip, near-horizontal
// sweeps, both directions, signed zero, and the intersection tolerance.
static int msl_test_stationary_queries(CollJoint* joint)
{
    static const float heights[] = {
        0.0F, -0.0F, 0.0001F, -0.0001F, 0.000101F, -0.000101F, 8, -8
    };
    int floor = joint->inner->floor_start;
    const MapLine* line = mpGetGroundCollLine()[floor].x0;
    float edge = mpGetGroundCollVtx()[line->v1_idx].pos.x;
    u32 state = 0xAB701F;
    mpBoundingCheck(-500, -500, 500, 500);
    for (int i = 0; i < 4096; ++i) {
        Vec3 pos[2] = { 0 }, normal[2] = { 0 };
        int id[2] = { -1, -1 };
        u32 flags[2] = { 0 };
        float ax, ay, bx, by;
        state = state * 1664525U + 1013904223U;
        ax = (i & 64) ? (s16) (state >> 16) / 256.0F
                      : edge + ((i >> 8) - 8) * 0.00001F;
        bx = (i & 128) ? (s16) state / 256.0F : ax;
        ay = heights[i & 7];
        by = heights[(i >> 3) & 7];
        bool a = mpCheckFloorRemap(ax, ay, bx, by, 0, pos, id, flags,
                                   normal, -1, -1, -1, NULL, NULL);
        bool b = mpCheckFloorRemap(ax, ay, bx, by, 0, pos + 1, id + 1,
                                   flags + 1, normal + 1, -1, -1, -1,
                                   msl_test_all_floors, NULL);
        if (a != b ||
            (a && (id[0] != id[1] || flags[0] != flags[1] ||
                   memcmp(pos, pos + 1, sizeof(Vec3)) ||
                   memcmp(normal, normal + 1, sizeof(Vec3)))))
        {
            fprintf(stderr, "floor sweep differs at %d (%a,%a)-(%a,%a)\n",
                    i, ax, ay, bx, by);
            return -1;
        }
#if defined(__AVX2__)
        if (a && !msl_mp_other_floor_possible(ax, ay, ay + 2, bx, by, -1)) {
            return -1;
        }
#endif
    }
    mpUncheckBounding();
    return 0;
}
#endif

int main(int argc, char** argv)
{
    static MslSmokeContext context;
    static const float spawn_x[] = { -60.0F, 0.0F, 60.0F };
    HSD_Archive* archive;
    MapCollData* coll_data = NULL;
    UnkStage6B0* ground_param = NULL;
    Vec3 contact = { 0 };
    Vec3 normal = { 0 };
    int line_id = -1;
    int i;
    u32 flags = 0;

    if (argc != 2) {
        fprintf(stderr, "usage: %s GAME_DATA_DIRECTORY\n", argv[0]);
        return 2;
    }

    if (msl_smoke_context_init(&context, argv[1]) != 0) {
        return 1;
    }
    archive =
        lbArchive_LoadSymbols("GrNLa.dat", (void**) &coll_data, "coll_data",
                              (void**) &ground_param, "grGroundParam", NULL);
    if (archive == NULL || coll_data == NULL || ground_param == NULL) {
        fprintf(stderr, "failed to load Final Destination collision data\n");
        return 1;
    }

    stage_info.coll_data = coll_data;
    stage_info.param = ground_param;
    stage_info.internal_stage_id = LAST;
    fprintf(stderr,
            "FD data: data=%p reloc=%p coll=%p verts=%p lines=%p joints=%p "
            "verts=%d lines=%d joints=%d floor=%d@%d scale=%g\n",
            (void*) archive->data, (void*) archive->reloc_info,
            (void*) coll_data, (void*) coll_data->verts,
            (void*) coll_data->lines, (void*) coll_data->joints,
            coll_data->vert_count, coll_data->line_count,
            coll_data->joint_count, coll_data->floor_count,
            coll_data->floor_start, ground_param->x0);
    fflush(stderr);
    mpColl_80041C78();
    fprintf(stderr, "mpColl initialized\n");
    fflush(stderr);
    mpLibLoad(stage_info.coll_data);
    fprintf(stderr, "mpLib initialized\n");
    fflush(stderr);

    for (i = 0; i < (int) (sizeof(spawn_x) / sizeof(spawn_x[0])); ++i) {
        if (!mpCheckFloor(spawn_x[i], 50.0F, spawn_x[i], -50.0F, 0.0F,
                          &contact, &line_id, &flags, &normal, -1, -1, -1,
                          NULL, NULL))
        {
            fprintf(stderr,
                    "source collision did not find FD floor at x=%.3f\n",
                    spawn_x[i]);
            return 1;
        }
        if (fabsf(contact.x - spawn_x[i]) > 0.001F ||
            fabsf(contact.y) > 0.001F || normal.y < 0.99F)
        {
            fprintf(stderr,
                    "unexpected FD floor contact: line=%d pos=(%.6f,%.6f) "
                    "normal=(%.6f,%.6f)\n",
                    line_id, contact.x, contact.y, normal.x, normal.y);
            return 1;
        }

        printf("source FD floor: line=%d pos=(%.3f,%.3f) "
               "normal=(%.3f,%.3f)\n",
               line_id, contact.x, contact.y, normal.x, normal.y);
    }
#ifdef MSL_CORE_NATIVE
    // A bound collision transform need not move. Its stationary walls can
    // reject a distant ECB; moving and degenerate walls must remain admitted.
    {
        CollJoint* joint = mpGetGroundCollJoint();
        CollLine* line = &mpGetGroundCollLine()[joint->inner->left_wall_start];
        CollVtx* vertices = mpGetGroundCollVtx();
        CollVtx* v0 = &vertices[line->x0->v0_idx];
        CollVtx* v1 = &vertices[line->x0->v1_idx];
        CollVtx saved;
        if (joint->inner->left_wall_count == 0) return 1;
        for (i = 0; i < coll_data->vert_count; ++i) {
            vertices[i].x10 = vertices[i].pos.x;
            vertices[i].x14 = vertices[i].pos.y;
        }
        joint->flags |= CollJoint_B8;
        if (msl_test_stationary_queries(joint) != 0) {
            return 1;
        }
        mpBoundingCheck(-500, -500, 500, 500);
        if (mpLib_LineBroadphase(-0.0F, 20, 0.0F, 30,
                                 CollLine_LeftWall, -1, -1) ||
            !mpLib_LineBroadphase(fminf(v0->pos.x, v1->pos.x) - 1,
                                  fminf(v0->pos.y, v1->pos.y) - 1,
                                  fmaxf(v0->pos.x, v1->pos.x) + 1,
                                  fmaxf(v0->pos.y, v1->pos.y) + 1,
                                  CollLine_LeftWall, -1, -1))
        {
            fprintf(stderr, "stationary transformed-wall broad phase failed\n");
            return 1;
        }
        // The mutator must make a previously packed wall ineligible.
        mpVtxSetPos(line->x0->v0_idx, v0->pos.x + 1, v0->pos.y);
        if (!mpLib_LineBroadphase(-1, 20, 1, 30,
                                  CollLine_LeftWall, -1, -1))
        {
            fprintf(stderr, "moving wall was incorrectly rejected\n");
            return 1;
        }
        mpVtxSetPos(line->x0->v0_idx, v0->x10, v0->x14);
        saved = *v1;
        mpVtxSetPos(line->x0->v1_idx, v0->pos.x, v0->pos.y);
        v1->x10 = v0->x10;
        v1->x14 = v0->x14;
        if (!mpLib_LineBroadphase(-1, 20, 1, 30,
                                  CollLine_LeftWall, -1, -1))
        {
            fprintf(stderr, "degenerate wall was incorrectly rejected\n");
            return 1;
        }
        *v1 = saved;
        mpUncheckBounding();
    }
    if (!msl_test_island_updates()) {
        fprintf(stderr, "moving collision order or endpoints differ\n");
        return 1;
    }
#endif
    msl_smoke_context_destroy(&context);
    return 0;
}
