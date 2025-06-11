# Memory management

Right now I'm using manual memory management, which keeps things simple and fast, but it's non ideal in some cases. 

## Pro/Cons

Arguments for RAII:

- If I wrap all necessary types into RAII objects, I can trivially copy them. With manual memory management I can't have such luxury, I have no idea how the original types were allocated, and how to copy them. RAII adds these copy semantics by default. The best example right now is in JsonRpc where I need to manually copy the argument vector. In RAII it woudl be a simple assignment, possibly with `Copy` call.
- RAII makes dealing with strings much nicer, however MMM has approaches with formatting functions, builders, and so on. Unforutnately often times you need to deal with strings inline.
- You need to carefully track which allocator you used for what, it may be avoided if I remove trivial copies (?)

Arguments for MMM:

- Finer control over allocation patterns (unsure)
  - Destructors can't take any parameters, so you need to keep hold of internal handles, this can proliferate RAII throughout the entire codebase. However, it might be almost entirely avoidable with allocators.

## Moving forward with RAII

If I decide to move forward with RAII, I'll need to integrate it in most of the codebase, RAII is invasive but the trade-off for shipping features faster may be worth it. As a consideration, when implementing RAII I will start adding profiling regions to the code, to catch any performance issues early on.

I should likely avoid using STL and add my own implementations of ref.cnt. among other things to keep track of how much data is copied and where.

## Mixing

I can mix both MMM and RAII, using MMM in cases where performance is critical.