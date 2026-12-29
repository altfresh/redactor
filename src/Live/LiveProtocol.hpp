#pragma once

#include "Basics/Types.hpp"

// What the live engine and the agent inside the program it runs say to each
// other, over a Unix socket. Both ends are always the same build on the same
// machine, so these are plain structs. Every message is a LiveMsg and then
// `size` bytes of body.
//
// The engine does all the linking: it knows where the arena is, picks the
// addresses itself and sends finished bytes, so a swap is one round trip.

enum LiveMsgType : U32
{
  LIVE_MSG_HELLO = 1,   // agent -> engine: LiveHello
  LIVE_MSG_RESOLVE,     // engine -> agent: NUL-terminated names, one after another
  LIVE_MSG_RESOLVED,    // agent -> engine: a U64 address per name (0: not found)
  LIVE_MSG_APPLY,       // engine -> agent: LiveApply, then what it counts, in its order
  LIVE_MSG_APPLIED,     // agent -> engine: LiveApplied
};

struct LiveMsg
{
  U32 type;
  U32 size;
};

struct LiveHello
{
  U64 pid;
  U64 exe_base;   // what the executable's addresses are relative to (0 if not PIE)
  U64 arena;      // reserved for patches, in reach of a 32-bit jump from the executable
  U64 arena_size;
};

struct LiveApply
{
  U32 segment_count;     // LiveSegment + its bytes, each
  U32 write_count;       // LiveWrite + the bytes it expects, each
  U32 frame_count;       // U64 addresses of zero-terminated .eh_frame to register
  U32 constructor_count; // U64 addresses of functions to run, in order
  U32 redirect_count;    // LiveRedirect
  U32 debug_count;       // U64 size + an ELF object for the debugger, each
};

enum LiveProt : U32 { LIVE_PROT_READ = 0, LIVE_PROT_WRITE = 1, LIVE_PROT_EXEC = 2 };

struct LiveSegment
{
  U64 address; // page aligned
  U64 size;
  U32 prot;
  U32 pad;
};

// Gives a variable of the program the value one in the patch has.
struct LiveWrite
{
  U64 to;
  U64 from; // in a segment of this patch
  U64 size;
  U64 expected; // how many bytes follow: what `to` must have now for any of this to happen; 0: anything
};

// Makes calls that reach `from` run `to`.
struct LiveRedirect
{
  U64 from;
  U64 to;
};

struct LiveApplied
{
  U32 ok;
  char error[252];
};
