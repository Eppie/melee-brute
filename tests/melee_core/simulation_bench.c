// One resident match. The only work between the clocks is the scalar step
// loop, with all controller inputs already in native format. See
// tools/performance/simulation.py for the paired runs and workload selection.
#include "runtime/batch.h"
#include "runtime/observation.h"
#include "runtime/scalar.h"
#include "runtime/subsystem_profile.h"

#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__linux__) && defined(__x86_64__)
#include <signal.h>
#include <sys/time.h>
#include <ucontext.h>
#endif

enum { FIRST_FRAME = -123, FRAME_LIMIT = 8 * 60 * 60 + 1 };

// Use the replay benchmark's FNV-1a convention. Compute once, outside the
// clocks, so separate builds can check their entire final observation.
static uint64_t digest(const MslCoreObservation* view) {
  const uint8_t* bytes = (const uint8_t*)view;
  uint64_t hash = UINT64_C(14695981039346656037);
  for (size_t i = 0; i < sizeof(*view); ++i) {
    hash = (hash ^ bytes[i]) * UINT64_C(1099511628211);
  }
  return hash;
}

static uint64_t nanoseconds(clockid_t id) {
  struct timespec ts;
  if (clock_gettime(id, &ts)) {
    perror("clock_gettime");
    exit(1);
  }
  return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

// An optional independent PC sample profile of the uninstrumented build.
// The program runs single-threaded and is linked without PIE. Store only
// interrupted instruction addresses in the handler. Resolve symbols offline.
#if defined(__linux__) && defined(__x86_64__)
enum { SAMPLE_LIMIT = 1000000 };
static volatile sig_atomic_t sample_count;
static uintptr_t pcs[SAMPLE_LIMIT];

static void sample_pc(int sig, siginfo_t* info, void* context) {
  (void)sig;
  (void)info;
  if (sample_count < SAMPLE_LIMIT) {
    ucontext_t* state = context;
    pcs[sample_count++] = state->uc_mcontext.gregs[REG_RIP];
  }
}

static void sampling(int active) {
  struct itimerval timer = {0};
  if (active) {
    timer.it_value.tv_usec = 1000;
    timer.it_interval.tv_usec = 1000;
  }
  if (setitimer(ITIMER_PROF, &timer, NULL)) {
    perror("setitimer");
    exit(1);
  }
}
#endif

static int run_case(MslCoreGameData* data, MslCoreMatch* match, const MslMatchConfig* spec,
                    const MslCoreInput* inputs, uint32_t frames, uint32_t runs, int sample) {
  static const MslCoreStageEvents events = {0};
  const MslCoreInput neutral = {0};
  MslCoreMatchConfig config;
  MslCoreObservation expected;
  uint64_t expected_digest = 0;
  uint32_t expected_seed = 0;
  if (msl_core_translate_config(spec, &config) || config.num_players != 2 ||
      config.stock_count != 4 || config.is_teams || config.match_damage_ratio != 1.0f) {
    return 1;
  }
  for (uint32_t pass = 0; pass <= runs; pass++) {
    MslCoreObservation end;
    uint64_t wall, cpu;
    if (msl_core_match_reset(match, data, &config, &neutral)) {
      return 1;
    }
    // Include the initial zero-input tick at -123 and the full countdown.
    if (!pass) {
      // Untimed preflight: stop at the first stockout, not after
      // the end-of-game pause, and retain the expected final state.
      for (uint32_t t = 0; t < frames; t++) {
        MslCoreTerminal terminal;
        if (msl_core_match_step(match, &inputs[t], match->random_seed, &events)) {
          return 1;
        }
        msl_core_match_write_terminal(match, spec->max_frame, &terminal);
        if (terminal.stockout || terminal.done) {
          frames = t + 1;
          break;
        }
      }
      if (msl_core_match_write_observation(match, 0, &expected)) {
        return 1;
      }
      expected_seed = match->random_seed;
      expected_digest = digest(&expected);
      continue;
    }

#ifdef MSL_SUBSYSTEM_PROFILE
    msl_subsystem_profile_reset();
    uint64_t started = msl_profile_cycles();
#endif
#if defined(__linux__) && defined(__x86_64__)
    if (sample) sampling(1);
#endif
    cpu = nanoseconds(CLOCK_THREAD_CPUTIME_ID);
    wall = nanoseconds(CLOCK_MONOTONIC);
    for (uint32_t t = 0; t < frames; t++) {
      if (msl_core_match_step(match, &inputs[t], match->random_seed, &events)) {
        return 1;
      }
    }
    wall = nanoseconds(CLOCK_MONOTONIC) - wall;
    cpu = nanoseconds(CLOCK_THREAD_CPUTIME_ID) - cpu;
#if defined(__linux__) && defined(__x86_64__)
    if (sample) sampling(0);
#endif
#ifdef MSL_SUBSYSTEM_PROFILE
    msl_profile_add(MSL_PROFILE_STEP, msl_profile_cycles() - started);
#endif
    if (msl_core_match_write_observation(match, 0, &end) || memcmp(&expected, &end, sizeof(end)) ||
        match->random_seed != expected_seed ||
        match->frame_id != FIRST_FRAME + (int32_t)frames - 1) {
      fprintf(stderr, "Run %u diverged from preflight\n", pass);
      return 1;
    }
    printf("run %u %u %" PRIu64 " %" PRIu64 " %08x %u %u %016" PRIx64 "\n", pass, frames, wall, cpu,
           expected_seed, end.slots[0].stocks, end.slots[1].stocks, expected_digest);
#ifdef MSL_SUBSYSTEM_PROFILE
    msl_subsystem_profile_report();
#endif
  }
  fflush(stdout);
  return 0;
}

int main(int argc, char** argv) {
  static MslCoreGameData data;
  static MslCoreMatch match;
  static MslCoreInput inputs[FRAME_LIMIT];
  MslMatchConfig spec;
  int sample = argc == 3 && !strcmp(argv[2], "--sample");
  if (argc != 2 && !sample) {
    fprintf(stderr, "Usage: simulation-bench DATA_RAW [--sample] < jobs\n");
    return 2;
  }
  if (sample) {
#if defined(__linux__) && defined(__x86_64__)
    struct sigaction action = {0};
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    action.sa_sigaction = sample_pc;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGPROF, &action, NULL)) return 1;
#else
    fprintf(stderr, "PC sampling requires Linux x86-64\n");
    return 2;
#endif
  }
  if (msl_core_game_data_init(&data, argv[1]) || msl_core_match_storage_init(&match)) {
    return 1;
  }
  // Each job consists of an API config, two u32s (frame count and
  // repetitions), then one MslInput per frame beginning at -123.
  _Static_assert(sizeof(MslInputPlayer) == offsetof(MslCoreInputPlayer, nml_main_x),
                 "native input prefix changed");
  for (;;) {
    uint32_t count, runs;
    size_t bytes = fread(&spec, 1, sizeof(spec), stdin);
    if (!bytes && feof(stdin)) break;
    if (bytes != sizeof(spec) || !fread(&count, sizeof(count), 1, stdin) ||
        !fread(&runs, sizeof(runs), 1, stdin) || !runs || runs == UINT32_MAX || !count ||
        count > FRAME_LIMIT) {
      fprintf(stderr, "Invalid simulation benchmark job\n");
      return 2;
    }
    for (uint32_t t = 0; t < count; t++) {
      MslInput raw;
      if (!fread(&raw, sizeof(raw), 1, stdin)) return 2;
      for (int i = 0; i < MSL_MAX_PLAYERS; ++i) {
        memcpy(&inputs[t].p[i], &raw.players[i], sizeof(raw.players[i]));
      }
    }
    if (run_case(&data, &match, &spec, inputs, count, runs, sample)) {
      fprintf(stderr, "Failed on stage %d, players %d/%d, seed %u\n", spec.stage,
              spec.players[0].character, spec.players[1].character, spec.random_seed);
      return 1;
    }
  }
#if defined(__linux__) && defined(__x86_64__)
  if (sample) {
    for (int i = 0; i < sample_count; ++i) printf("pc %#" PRIxPTR "\n", pcs[i]);
  }
#endif
  msl_core_match_destroy(&match);
  msl_core_game_data_deinit(&data);
  return 0;
}
