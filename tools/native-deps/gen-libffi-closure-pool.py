#!/usr/bin/env python3
"""gen-libffi-closure-pool.py - regenerates the static closure pool in libffi's src/wasm/ffi.c (libffi.patch).

Wasm cannot make a function at runtime that every pthread's table can see, so libffi.patch builds closures from a pool of
wrappers emitted ahead of time: for each signature, FFI_WASM_STATIC_CLOSURE_POOL_SIZE functions, each forwarding to its
own ffi_closure slot. ffi_alloc_prep_closure claims a free slot of the cif's signature; a signature not in the pool
fails with FFI_BAD_TYPEDEF. This script writes that pool from signature lists.

Signature notation, one per line (# comments allowed): RET_ARGS, e.g. V_PPI, I_PJ, V_ (no arguments).
  RET  V void, I int32, J int64, F float, D double, P pointer, S struct/long double returned through an sret pointer
  ARGS I, J, F, D, P (a struct argument is passed as P)
At most 11 arguments (FFI_WASM_CLOSURE_MAX_ARGS).

  gen-libffi-closure-pool.py --splice libffi/src/wasm/ffi.c closure-sigs/*.txt
  gen-libffi-closure-pool.py closure-sigs/lwjgl.txt > pool.c
"""
import argparse
import re
import sys

MAX_ARGS = 11
CTYPE = {"I": "uint32_t", "J": "uint64_t", "F": "float", "D": "double", "P": "void *"}
CAT = {"V": "WASM_CAT_VOID", "I": "WASM_CAT_I32", "J": "WASM_CAT_I64", "F": "WASM_CAT_F32",
       "D": "WASM_CAT_F64", "P": "WASM_CAT_PTR", "S": "WASM_CAT_SRET"}
SIG_RE = re.compile(r"^([VIJFDPS])_([IJFDP]*)$")

BEGIN = "/*\n * Generated closure signature pool"
END_RE = re.compile(r"^static ffi_wasm_closure_signature ffi_wasm_closure_signatures\[\] = \{\n.*?^\};\n", re.M | re.S)


def read_sigs(paths):
    sigs = set()
    for path in paths:
        with open(path) as f:
            for lineno, line in enumerate(f, 1):
                line = line.split("#", 1)[0].strip()
                if not line:
                    continue
                m = SIG_RE.match(line)
                if not m:
                    sys.exit(f"{path}:{lineno}: bad signature {line!r}")
                if len(m.group(2)) > MAX_ARGS:
                    sys.exit(f"{path}:{lineno}: {line} has more than {MAX_ARGS} arguments")
                sigs.add(line)
    # ordered by return category, then arity, then argument letters: the order the pool has always had
    return sorted(sigs, key=lambda s: (s[0], len(s) - 2, s[2:]))


def wrapper(sig, i):
    ret, args = sig[0], sig[2:]
    params = [f"{CTYPE[c]} a{n}" for n, c in enumerate(args)]
    if ret == "S":
        params.insert(0, "void *ret_ptr")
    rtype = CTYPE.get(ret, "void")
    argv = "{" + ", ".join(f"&a{n}" for n in range(len(args))) + "}" if args else "{NULL}"
    out = [f"static {rtype} ffi_wasm_wrapper_{sig}_{i}({', '.join(params) or 'void'})", "{",
           f"  ffi_wasm_closure_slot *slot = &ffi_wasm_slots_{sig}[{i}];",
           f"  void *args[] = {argv};"]
    if ret in CTYPE:
        out += [f"  {CTYPE[ret]} ret;",
                "  slot->closure.fun(slot->closure.cif, &ret, args, slot->closure.user_data);",
                "  return ret;"]
    else:
        rv = "ret_ptr" if ret == "S" else "NULL"
        out.append(f"  slot->closure.fun(slot->closure.cif, {rv}, args, slot->closure.user_data);")
    out.append("}")
    return "\n".join(out) + "\n"


def generate(sigs, pool_size):
    out = [BEGIN + " (gen-libffi-closure-pool.py).\n",
           " * Ret categories: V/I/J/F/D/P and S (struct/long double return via sret pointer).\n",
           " * Arg categories: I/J/F/D/P (struct args are normalized to pointer).\n",
           " */\n\n"]
    for sig in sigs:
        out.append(f"static ffi_wasm_closure_slot ffi_wasm_slots_{sig}[FFI_WASM_STATIC_CLOSURE_POOL_SIZE];\n")
    out.append("\n")
    for sig in sigs:
        for i in range(pool_size):
            out.append(wrapper(sig, i) + "\n")
    for sig in sigs:
        refs = ", ".join(f"(void *)ffi_wasm_wrapper_{sig}_{i}" for i in range(pool_size))
        out.append(f"static void *ffi_wasm_wrappers_{sig}[FFI_WASM_STATIC_CLOSURE_POOL_SIZE] = {{{refs}}};\n")
    out.append("\nstatic ffi_wasm_closure_signature ffi_wasm_closure_signatures[] = {\n")
    for sig in sigs:
        args = sig[2:]
        out += ["  {\n",
                f"    .ret_cat = {CAT[sig[0]]},\n",
                f"    .nargs = {len(args)},\n",
                f"    .arg_cat = {{{', '.join(CAT[c] for c in args)}}},\n",
                f"    .slots = ffi_wasm_slots_{sig},\n",
                f"    .wrappers = ffi_wasm_wrappers_{sig},\n",
                "  },\n"]
    out.append("};\n")
    return "".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sig_files", nargs="+")
    ap.add_argument("--splice", metavar="FFI_C", help="replace the generated pool in this ffi.c in place")
    ap.add_argument("--pool-size", type=int, default=32,
                    help="wrappers per signature; must equal FFI_WASM_STATIC_CLOSURE_POOL_SIZE (default 32)")
    args = ap.parse_args()

    sigs = read_sigs(args.sig_files)
    pool = generate(sigs, args.pool_size)
    if not args.splice:
        sys.stdout.write(pool)
        return

    with open(args.splice) as f:
        src = f.read()
    m = re.search(r"#define FFI_WASM_STATIC_CLOSURE_POOL_SIZE (\d+)", src)
    if not m or int(m.group(1)) != args.pool_size:
        sys.exit(f"{args.splice}: FFI_WASM_STATIC_CLOSURE_POOL_SIZE is not {args.pool_size}")
    start = src.find(BEGIN)
    end = END_RE.search(src, start if start >= 0 else 0)
    if start < 0 or not end:
        sys.exit(f"{args.splice}: generated closure pool not found")
    with open(args.splice, "w") as f:
        f.write(src[:start] + pool + src[end.end():])
    print(f"[gen-libffi-closure-pool] {args.splice}: {len(sigs)} signatures x {args.pool_size} slots", file=sys.stderr)


main()
