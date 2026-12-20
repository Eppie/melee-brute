#ifndef MSL_CORE_RUNTIME_BRUTE_H
#define MSL_CORE_RUNTIME_BRUTE_H

#include "runtime/batch.h"

// Search over one match: exact take-back, a hash of the whole match state,
// and the two-player forced-first-hit search. See api.h for the contract.
typedef struct MslCoreBrute MslCoreBrute;

MslCoreResult msl_core_brute_create(MslCoreBatch* batch, uint32_t match_index,
                                    uint32_t level_count,
                                    MslCoreBrute** out_brute);
void msl_core_brute_destroy(MslCoreBrute* brute);
MslCoreResult msl_core_brute_fork(MslCoreBrute* brute,
                                  struct MslCoreMatch* destination,
                                  const struct MslCoreMatch* source);
MslCoreResult msl_core_brute_open(MslCoreBrute* brute);
MslCoreResult msl_core_brute_reset(MslCoreBrute* brute);
MslCoreResult msl_core_brute_checkpoint(MslCoreBrute* brute, uint32_t level);
MslCoreResult msl_core_brute_rollback(MslCoreBrute* brute, uint32_t level);
MslCoreResult msl_core_brute_hash(MslCoreBrute* brute, uint64_t hash[2]);
MslCoreResult msl_core_brute_step(MslCoreBrute* brute, const MslInput* input);

MslCoreResult msl_core_brute_begin(MslCoreBrute* brute,
                                   const MslBruteRules* rules, void* table,
                                   size_t table_bytes, int exact);
MslCoreResult msl_core_brute_share(MslCoreBrute* brute, void* busy,
                                   size_t busy_bytes);
MslCoreResult msl_core_brute_play(MslCoreBrute* brute, int32_t attacker,
                                  int32_t defender, MslBrutePlay* out);
MslCoreResult msl_core_brute_options(MslCoreBrute* brute, int32_t attacker,
                                     int32_t defender, int32_t attackers[],
                                     uint32_t* attacker_count,
                                     int32_t defenders[],
                                     uint32_t* defender_count);
MslCoreResult msl_core_brute_trapped(MslCoreBrute* brute, int32_t* out_trapped);
MslCoreResult msl_core_brute_ruled(MslCoreBrute* brute, int32_t frames,
                                   int32_t attacker, int32_t defender,
                                   int32_t* out_whose);
MslCoreResult msl_core_brute_search(MslCoreBrute* brute, int32_t frames,
                                    int32_t attacker, int32_t defender,
                                    uint32_t level, int attacking,
                                    int32_t* out_holds);
MslCoreResult msl_core_brute_stats(const MslCoreBrute* brute,
                                   MslBruteStats* out);

MslCoreResult msl_core_brute_eval_lines(MslCoreBrute* brute, const MslInput* menu,
                                        uint32_t menu_count, const uint8_t* lines,
                                        const uint16_t* lengths, uint32_t count,
                                        uint32_t stride, uint32_t cap,
                                        const MslLineParams* params, uint32_t level,
                                        int16_t* out_frame);
MslCoreResult msl_core_brute_expand(MslCoreBrute* brute, const MslInput* menu,
                                    uint32_t menu_count, const uint8_t* lines,
                                    const uint16_t* lengths, uint32_t count,
                                    uint32_t stride, uint32_t limit,
                                    const MslLineParams* params, uint32_t level,
                                    uint64_t* out_key, float* out_score,
                                    uint8_t* out_status);
MslCoreResult msl_core_brute_hitboxes(MslCoreBrute* brute, uint32_t player, float* out);
MslCoreResult msl_core_brute_variants(const uint8_t* best, uint32_t length,
                                      uint32_t menu_count, uint64_t rng_seed,
                                      uint32_t limit, uint8_t* out_lines,
                                      uint16_t* out_lengths, uint32_t stride,
                                      uint32_t* out_count);

#endif
