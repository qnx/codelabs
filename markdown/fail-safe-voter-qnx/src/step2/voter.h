/* Shared by the voter and its clients. */
#pragma once
#include <devctl.h>
#include <stdint.h>
#include <sys/neutrino.h>

#define VOTER_PATH  "/dev/voter"
#define NCLIENTS    2                       /* two voters: A and B */
#define TICK_NS     50000000LL              /* one voting frame every 50 ms */
#define PULSE_FRAME (_PULSE_CODE_MINAVAIL + 2)   /* voter -> client: "frame N has started" (the pulse value is N) */

enum { VOTE_GO = 0, VOTE_STOP = 1 };

typedef struct { uint32_t channel; int32_t pid, chid; } voter_hello_t;   /* "I am A (0) or B (1); pulse me on this channel" */
typedef struct { uint32_t frame, value; } voter_vote_t;                  /* "for frame N my vote is GO or STOP" */

#define DCMD_VOTER_HELLO __DIOT(_DCMD_MISC, 0x01, voter_hello_t)
#define DCMD_VOTER_VOTE  __DIOT(_DCMD_MISC, 0x02, voter_vote_t)
