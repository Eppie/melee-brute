// Compare speed-adjusted landing rows with the incremental track decoder.
// Exercise both initial rates, filtered tracks and rate changes mid-flight.
#include "runtime/context.h"
#include "runtime/scalar.h"
#include "lb/lbanim.h"

#include <baselib/aobj.h>
#include <baselib/jobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int check_landing(const MslFighterPosePrograms* sets[2], MslFighterPose* pose,
                         unsigned index, unsigned lag, unsigned mode)
{
    const MslFighterPoseProgramNode* program_node = &sets[0]->nodes[index];
    FigaTree* tree = sets[0]->programs[program_node->program_index].tree;
    HSD_JObj joints[2] = { 0 };
    MslFighterPoseJoint* nodes[2];
    float rate = (tree->frames + 0.1F) / lag;

    pose->joint_count = pose->track_used = 0;
    for (unsigned i = 0; i < 2; i++) {
        msl_context_fighter_pose_programs = sets[i];
        HSD_JObj* joint = &joints[i];
        joint->flags = JOBJ_CLASSICAL_SCALE | JOBJ_MTX_DIRTY;
        joint->scale = (Vec3) { 1, 1, 1 };
        msl_fighter_pose_register_tree(joint);
        nodes[i] = (MslFighterPoseJoint*) joint->aobj;
        msl_fighter_pose_attach_figa(joint, tree, tree->tracks + program_node->track_start,
                                      program_node->track_count, mode & 1);
        msl_fighter_pose_request_joint(joint, 0.0F);
    }
    for (unsigned frame = 0; frame <= lag + 1; ++frame) {
        float current = (mode & 1) && frame == 0 ? 1.0F : rate;
        if ((mode & 2) && frame > lag / 2) current = 1.125F;
        for (unsigned i = 0; i < 2; ++i) {
            msl_context_fighter_pose_programs = sets[i];
            msl_fighter_pose_set_tree_rate(&joints[i], current);
            joints[i].flags &= ~JOBJ_MTX_DIRTY;
            msl_fighter_pose_animate_joint(&joints[i]);
        }
        if ((frame == 1 && lag > 1 && nodes[0]->landing_lag != lag) ||
            nodes[1]->landing_lag != 0 ||
            joints[0].flags != joints[1].flags || nodes[0]->flags != nodes[1]->flags ||
            memcmp(&joints[0].rotate, &joints[1].rotate, sizeof(joints[0].rotate)) ||
            memcmp(&joints[0].scale, &joints[1].scale, sizeof(Vec3)) ||
            memcmp(&joints[0].translate, &joints[1].translate, sizeof(Vec3)) ||
            memcmp(&nodes[0]->curr_frame, &nodes[1]->curr_frame, sizeof(float)))
        {
            fprintf(stderr, "landing mismatch node=%u lag=%u mode=%u frame=%u\n",
                    index, lag, mode, frame);
            return -1;
        }
    }
    return 0;
}

int main(int argc, char** argv)
{
    static MslCoreGameData data;
    static MslCoreMatch match;
    MslCoreMatchConfig config = { 0 };
    MslCoreInput input = { 0 };
    config.stage_id = MSL_STAGE_BATTLEFIELD;
    config.frame_id = -123;
    config.initial_random_seed = config.frame_pre_random_seed = 1;
    config.match_damage_ratio = 1;
    config.num_players = 2;
    config.stock_count = 4;
    config.players[0].char_id = config.players[1].char_id = 1;
    if (argc < 2 || msl_core_game_data_init(&data, argv[1])) return 1;

    // Only the reference program descriptors change. Both runs use the
    // original immutable data, clock, field masks and integer samples.
    MslFighterPosePrograms reference = data.fighter_pose_programs;
    size_t bytes = reference.program_count * sizeof(*reference.programs);
    reference.programs = malloc(bytes);
    if (!reference.programs) return 1;
    memcpy(reference.programs, data.fighter_pose_programs.programs, bytes);
    for (unsigned i = 0; i < reference.program_count; ++i) {
        reference.programs[i].row_count = reference.programs[i].sample_count;
    }
    if (msl_core_match_init(&match, &data, &config, &input)) return 1;
    msl_core_bind_match(&match);
    const MslFighterPosePrograms* sets[] = { &data.fighter_pose_programs, &reference };
    unsigned checked = 0;
    for (unsigned i = 0; i < reference.node_count; ++i) {
        const MslFighterPoseProgramNode* node = &reference.nodes[i];
        const MslFighterPoseProgram* program = &sets[0]->programs[node->program_index];
        if (program->row_count == program->sample_count || !node->sample_count) continue;
        for (unsigned lag = 1; lag <= MSL_POSE_MAX_LAG; ++lag) {
            if (argc == 2 && lag != 7 && lag != 10 && lag != 34) continue;
            for (unsigned mode = 0; mode < 4; ++mode) {
                if (check_landing(sets, &match.fighter_pose, i, lag, mode)) return 1;
                checked++;
            }
        }
    }
    msl_context_fighter_pose_programs = sets[0];
    free(reference.programs);
    msl_core_match_destroy(&match);
    msl_core_game_data_deinit(&data);
    printf("landing samples match decoder in %u cases\n", checked);
    return !checked;
}
