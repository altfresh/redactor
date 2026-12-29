#!/usr/bin/env python3
"""synth.py SPEC.json  -> writes harness.cpp

SPEC fields:
  name        qualified function name as written in the file, e.g. "Utf8::Length"
  args        ordered decoder tokens; each maps to one or more C++ args:
                str      -> std::string_view         (R.str())
                cstr     -> const char*              (R.cstr())
                cstrlen  -> const char*, size_t       (two args)
                i8..i64, u8..u64, bool, f32, f64
  ret         int|uint|bool|f32|f64|str|vecpair   (for storage/compare/show)
  old/new     {rev,file}
  repo        path to git repo
  incdir      include dir for the repo (e.g. "src")
  includes_extra  optional list of #include lines forced at global scope
"""
import sys, json, subprocess, os

HERE = os.path.dirname(os.path.abspath(__file__))

def prep(repo, rev, path):
    out = subprocess.check_output([sys.executable, os.path.join(HERE, "prep.py"), repo, rev, path])
    return json.loads(out)

ARGMAP = {
    "str": ("std::string_view {v} = R.str();", ["{v}"]),
    "cstr": ("const char* {v} = R.cstr();", ["{v}"]),
    "cstrlen": ("size_t {v}_n=0; const char* {v} = R.cstr(&{v}_n);", ["{v}", "{v}_n"]),
    "i8": ("int8_t {v}=R.i8();", ["{v}"]), "u8": ("uint8_t {v}=R.u8();", ["{v}"]),
    "i16": ("int16_t {v}=R.i16();", ["{v}"]), "u16": ("uint16_t {v}=R.u16();", ["{v}"]),
    "i32": ("int32_t {v}=R.i32();", ["{v}"]), "u32": ("uint32_t {v}=R.u32();", ["{v}"]),
    "i64": ("int64_t {v}=R.i64();", ["{v}"]), "u64": ("uint64_t {v}=R.u64();", ["{v}"]),
    "bool": ("bool {v}=R.boolean();", ["{v}"]), "f32": ("float {v}=R.f32();", ["{v}"]),
    "f64": ("double {v}=R.f64();", ["{v}"]),
}

def build(spec):
    repo = spec["repo"]
    o = prep(repo, spec["old"]["rev"], spec["old"]["file"])
    n = prep(repo, spec["new"]["rev"], spec["new"]["file"])
    incs = []
    for inc in o["includes"] + n["includes"] + spec.get("includes_extra", []):
        if inc not in incs:
            incs.append(inc)

    decls, uses = [], []
    for k, tok in enumerate(spec["args"]):
        v = f"a{k}"
        decl, u = ARGMAP[tok]
        decls.append(decl.format(v=v))
        uses += [x.format(v=v) for x in u]
    argdecl = "\n  ".join(decls)
    arglist = ", ".join(uses)
    # build the input-rendering expression (decoded args, replayable)
    show_parts = []
    for k, tok in enumerate(spec["args"]):
        v = f"a{k}"
        show_parts.append(f'"{v}=" + dc::show({v})')
    showin = ' + ", " + '.join(show_parts) if show_parts else '""'

    ret = spec["ret"]
    if ret == "str":
        callo = f"std::string va = std::string(Old::{spec['name']}({arglist}));"
        calln = f"std::string vb = std::string(New::{spec['name']}({arglist}));"
    else:
        callo = f"auto va = Old::{spec['name']}({arglist});"
        calln = f"auto vb = New::{spec['name']}({arglist});"

    inc_text = "\n".join(incs)
    H = f'''// AUTO-GENERATED differential harness for {spec['name']}
{inc_text}
#include <csetjmp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <unistd.h>
#include "{HERE}/typedgen.hpp"

namespace Old {{
{o["body"]}
}}
namespace New {{
{n["body"]}
}}

// --- one differential call: 0 = same, 1 = differ (and, with DC_REPORT, prints) ---
static sigjmp_buf g_jb; static volatile int g_side;
static void on_alarm(int){{ siglongjmp(g_jb, 1); }}

static int one(const uint8_t* data, size_t size, bool report) {{
  dc::Reader R(data, size);
  {argdecl}
  // --- run OLD under a watchdog + exception capture ---
  bool ta=false, toa=false; std::string ea;
  {"std::string va;" if ret=="str" else "decltype(Old::"+spec['name']+"("+arglist+")) va = decltype(Old::"+spec['name']+"("+arglist+"))();"}
  g_side=0;
  if (sigsetjmp(g_jb,1)==0) {{ alarm(2); try {{ {callo.replace("std::string va = ","va = ").replace("auto va = ","va = ")} }}
    catch (const std::exception& e) {{ ta=true; ea = std::string("exc:")+e.what(); }}
    catch (...) {{ ta=true; ea="exc:unknown"; }}
    alarm(0);
  }} else {{ toa=true; alarm(0); }}
  // --- run NEW under a watchdog + exception capture ---
  bool tb=false, tob=false; std::string eb;
  {"std::string vb;" if ret=="str" else "decltype(New::"+spec['name']+"("+arglist+")) vb = decltype(New::"+spec['name']+"("+arglist+"))();"}
  g_side=1;
  if (sigsetjmp(g_jb,1)==0) {{ alarm(2); try {{ {calln.replace("std::string vb = ","vb = ").replace("auto vb = ","vb = ")} }}
    catch (const std::exception& e) {{ tb=true; eb = std::string("exc:")+e.what(); }}
    catch (...) {{ tb=true; eb="exc:unknown"; }}
    alarm(0);
  }} else {{ tob=true; alarm(0); }}

  bool same;
  if (toa || tob) same = (toa==tob);            // a hang on one side only = differ
  else if (ta || tb) same = (ta==tb) && ea==eb; // exception vs value, or different what()
  else same = dc::eq(va, vb);

  if (!same && report) {{
    auto outcome = [&](bool to,bool th,const std::string&e,auto&v)->std::string{{
      if(to) return "TIMEOUT(did not terminate)"; if(th) return e; return dc::show(v); }};
    std::string in = {showin};
    printf("{{\\"differ\\":true,\\"in\\":\\"%s\\",\\"old\\":\\"%s\\",\\"new\\":\\"%s\\"}}\\n",
      dc::jesc(in).c_str(), dc::jesc(outcome(toa,ta,ea,va)).c_str(), dc::jesc(outcome(tob,tb,eb,vb)).c_str());
  }}
  return same ? 0 : 1;
}}

#ifdef DC_LIBFUZZER
extern "C" int LLVMFuzzerInitialize(int*, char***) {{ signal(SIGALRM, on_alarm); return 0; }}
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {{
  if (one(d, n, false)) __builtin_trap();   // the crashing input IS the counterexample
  return 0;
}}
#else
#include <string>
int main(int argc, char** argv) {{
  signal(SIGALRM, on_alarm);
  if (argc>=3 && std::string(argv[1])=="--replay") {{
    FILE* f=fopen(argv[2],"rb"); if(!f){{fprintf(stderr,"open\\n");return 2;}}
    std::string b; int c; while((c=fgetc(f))!=EOF) b.push_back((char)c); fclose(f);
    int r = one((const uint8_t*)b.data(), b.size(), true);
    if (!r) printf("{{\\"differ\\":false}}\\n");
    return 0;
  }}
  if (argc>=3 && std::string(argv[1])=="--exhaustive") {{
    int K=atoi(argv[2]);              // all byte buffers of length 0..K
    unsigned long long tried=0;
    std::string buf;
    std::function<int(int)> rec = [&](int depth)->int{{
      if (one((const uint8_t*)buf.data(), buf.size(), true)) return 1;
      tried++;
      if ((int)buf.size()>=K) return 0;
      for (int b=0;b<256;b++){{ buf.push_back((char)b); if(rec(depth+1)) return 1; buf.pop_back(); }}
      return 0;
    }};
    int found = rec(0);
    if (!found) printf("{{\\"exhausted\\":true,\\"upto_len\\":%d,\\"tried\\":%llu}}\\n", K, tried);
    return 0;
  }}
  fprintf(stderr,"usage: --replay FILE | --exhaustive K\\n"); return 2;
}}
#endif
'''
    return H

def _decode_block(tokens, prefix):
    """Emit decl lines + the list of C++ arg expressions for `tokens`."""
    decls, uses = [], []
    for k, tok in enumerate(tokens):
        v = f"{prefix}{k}"
        decl, u = ARGMAP[tok]
        decls.append("  " + decl.format(v=v))
        uses += [x.format(v=v) for x in u]
    return "\n".join(decls), ", ".join(uses)

def _sig_block(ns, obj, spec, margs, show_args):
    """C++ that computes one side's observable signature string for a step into
    a fresh `std::string sig`. ns = 'Old'/'New', obj = object expr."""
    ret = spec["ret"]
    if ret == "void":
        call = f"{obj}.{spec['method']}({margs});"
        retsig = f'{call} sig = "void";'
    else:
        retsig = f'sig = dc::show({obj}.{spec["method"]}({margs}));'
    obs = ""
    for o in spec.get("observers", []):
        oargs = ", ".join(show_args.get(o["name"], []))
        obs += f'\n      sig += std::string("|{o["name"]}=") + dc::show({obj}.{o["name"]}({oargs}));'
    return f'''{{ bool to=false; std::string ex;
    if (sigsetjmp(g_jb,1)==0) {{ alarm(2);
      try {{ {retsig}{obs} }}
      catch (const std::exception& e) {{ sig = std::string("exc:")+e.what(); }}
      catch (...) {{ sig = "exc:unknown"; }}
      alarm(0);
    }} else {{ sig = "TIMEOUT"; alarm(0); }}
  }}'''

def build_method(spec):
    repo = spec["repo"]
    o = prep(repo, spec["old"]["rev"], spec["old"]["file"])
    n = prep(repo, spec["new"]["rev"], spec["new"]["file"])
    incs = []
    for inc in o["includes"] + n["includes"] + spec.get("includes_extra", []):
        if inc not in incs: incs.append(inc)
    inc_text = "\n".join(incs)
    cls = spec["class"]; SEQ = spec.get("seq_len", 8)

    ctor_decls, ctor_use = _decode_block(spec.get("ctor_args", []), "c")
    marg_decls, marg_use = _decode_block(spec.get("method_args", []), "m")
    margs_show = ' + ", " + '.join([f'"m{k}=" + dc::show(m{k})' for k in range(len(spec.get("method_args", [])))]) or '""'
    # observer args: decode once per step, shared old/new
    obs_arg_decls = []; show_args = {}
    for oi, ob in enumerate(spec.get("observers", [])):
        d, _ = _decode_block(ob.get("args", []), f"o{oi}_")
        if d: obs_arg_decls.append(d)
        show_args[ob["name"]] = [f"o{oi}_{j}" for j in range(len(ob.get("args", [])))]
    obs_decl_text = "\n".join(obs_arg_decls)

    sig_old = _sig_block("Old", "(*oldo)", spec, marg_use, show_args)
    sig_new = _sig_block("New", "(*newo)", spec, marg_use, show_args)

    H = f'''// AUTO-GENERATED differential harness (METHOD) for {cls}::{spec['method']}
{inc_text}
#include <csetjmp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <optional>
#include <unistd.h>
#include "{HERE}/typedgen.hpp"

namespace Old {{
{o["body"]}
}}
namespace New {{
{n["body"]}
}}

static sigjmp_buf g_jb;
static void on_alarm(int){{ siglongjmp(g_jb, 1); }}

static int one(const uint8_t* data, size_t size, bool report) {{
  dc::Reader R(data, size);
{ctor_decls}
  // construct both objects with the SAME ctor args, under a watchdog
  std::optional<Old::{cls}> oldo; std::string cto;
  if (sigsetjmp(g_jb,1)==0) {{ alarm(2);
    try {{ oldo.emplace({ctor_use}); }} catch(const std::exception&e){{cto=std::string("exc:")+e.what();}} catch(...){{cto="exc:unknown";}}
    alarm(0);
  }} else {{ cto="TIMEOUT"; alarm(0); }}
  std::optional<New::{cls}> newo; std::string ctn;
  if (sigsetjmp(g_jb,1)==0) {{ alarm(2);
    try {{ newo.emplace({ctor_use}); }} catch(const std::exception&e){{ctn=std::string("exc:")+e.what();}} catch(...){{ctn="exc:unknown";}}
    alarm(0);
  }} else {{ ctn="TIMEOUT"; alarm(0); }}
  if (cto != ctn) {{
    if (report) printf("{{\\"differ\\":true,\\"where\\":\\"constructor\\",\\"old\\":\\"%s\\",\\"new\\":\\"%s\\"}}\\n",
      dc::jesc(cto).c_str(), dc::jesc(ctn).c_str());
    return cto!=ctn;
  }}
  if (!oldo || !newo) return 0;  // both failed to construct identically

  for (int step = 0; step < {SEQ}; step++) {{
{marg_decls}
{obs_decl_text}
    std::string sig;
    {sig_old}
    std::string so = sig; sig.clear();
    {sig_new}
    std::string sn = sig;
    if (so != sn) {{
      if (report) {{
        std::string margs_show = {margs_show};
        printf("{{\\"differ\\":true,\\"step\\":%d,\\"in\\":\\"%s\\",\\"old\\":\\"%s\\",\\"new\\":\\"%s\\"}}\\n",
          step, dc::jesc(margs_show).c_str(), dc::jesc(so).c_str(), dc::jesc(sn).c_str());
      }}
      return 1;
    }}
  }}
  return 0;
}}

#ifdef DC_LIBFUZZER
extern "C" int LLVMFuzzerInitialize(int*, char***) {{ signal(SIGALRM, on_alarm); return 0; }}
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {{ if (one(d,n,false)) __builtin_trap(); return 0; }}
#else
int main(int argc, char** argv) {{
  signal(SIGALRM, on_alarm);
  if (argc>=3 && std::string(argv[1])=="--replay") {{
    FILE* f=fopen(argv[2],"rb"); if(!f) return 2;
    std::string b; int c; while((c=fgetc(f))!=EOF) b.push_back((char)c); fclose(f);
    if (!one((const uint8_t*)b.data(), b.size(), true)) printf("{{\\"differ\\":false}}\\n");
    return 0;
  }}
  fprintf(stderr,"usage: --replay FILE\\n"); return 2;
}}
#endif
'''
    return H

if __name__ == "__main__":
    spec = json.load(open(sys.argv[1]))
    gen = build_method if spec.get("kind") == "method" else build
    open("harness.cpp", "w").write(gen(spec))
    print("wrote harness.cpp")
