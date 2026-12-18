#!/usr/bin/env python3
"""jna-api-scan.py - checks a JNA jar (build-jna.sh's out/<variant>/jna.jar) against what is compiled against JNA.

  jna-api-scan.py refs JNA_JAR CONSUMER_JAR...
      Every com/sun/jna class, field and method the consumers (oshi, text2speech, Minecraft clients, mods) reference
      must resolve in JNA_JAR. Exits 1 if any does not.

  jna-api-scan.py api JNA_JAR OLD_JNA_JAR...
      Lists the public and protected API of older JNA jars (core, platform) that JNA_JAR no longer has. Informational.

Reads class files directly (no JDK needed). The jars the Minecraft versions ship are in their version JSONs, e.g.
https://libraries.minecraft.net/net/java/dev/jna/jna/4.4.0/jna-4.4.0.jar.
"""
import struct
import sys
import zipfile

PREFIX = "com/sun/jna/"
OBJECT_METHODS = {"toString", "equals", "hashCode", "getClass", "clone", "finalize", "notify", "notifyAll", "wait"}


def parse_class(data):
    if data[:4] != b"\xca\xfe\xba\xbe":
        return None
    off = 8
    (count,) = struct.unpack_from(">H", data, off)
    off += 2
    cp = [None] * count
    i = 1
    while i < count:
        tag = data[off]
        off += 1
        if tag == 1:
            (ln,) = struct.unpack_from(">H", data, off)
            cp[i] = ("utf8", data[off + 2:off + 2 + ln].decode("utf-8", "replace"))
            off += 2 + ln
        elif tag in (3, 4):
            off += 4
        elif tag in (5, 6):
            off += 8
            i += 1
        elif tag == 7:
            cp[i] = ("class", struct.unpack_from(">H", data, off)[0])
            off += 2
        elif tag in (8, 16, 19, 20):
            off += 2
        elif tag in (9, 10, 11):
            c, nt = struct.unpack_from(">HH", data, off)
            cp[i] = ({9: "field", 10: "method", 11: "method"}[tag], c, nt)
            off += 4
        elif tag == 12:
            cp[i] = ("nt",) + struct.unpack_from(">HH", data, off)
            off += 4
        elif tag == 15:
            off += 3
        elif tag in (17, 18):
            off += 4
        else:
            raise ValueError(f"bad constant pool tag {tag}")
        i += 1

    def utf8(k):
        return cp[k][1]

    def cname(k):
        return utf8(cp[k][1])

    access, this, sup = struct.unpack_from(">HHH", data, off)
    off += 6
    (ni,) = struct.unpack_from(">H", data, off)
    off += 2
    ifaces = [cname(struct.unpack_from(">H", data, off + 2 * j)[0]) for j in range(ni)]
    off += 2 * ni
    members = {"field": {}, "method": {}}
    for kind in ("field", "method"):
        (n,) = struct.unpack_from(">H", data, off)
        off += 2
        for _ in range(n):
            acc, name_i, desc_i, attrs = struct.unpack_from(">HHHH", data, off)
            off += 8
            members[kind][(utf8(name_i), utf8(desc_i))] = acc
            for _ in range(attrs):
                (ln,) = struct.unpack_from(">I", data, off + 2)
                off += 6 + ln
    refs = set()
    classes = set()
    for e in cp:
        if e is None:
            continue
        if e[0] == "class":
            classes.add(utf8(e[1]).lstrip("[").removeprefix("L").removesuffix(";"))
        elif e[0] in ("field", "method"):
            nt = cp[e[2]]
            refs.add((e[0], cname(e[1]), utf8(nt[1]), utf8(nt[2])))
    return dict(name=cname(this), super=cname(sup) if sup else None, ifaces=ifaces, access=access,
                members=members, refs=refs, classes=classes)


def load_jars(paths):
    out = {}
    for path in paths:
        with zipfile.ZipFile(path) as z:
            for n in z.namelist():
                if n.endswith(".class") and not n.startswith("META-INF/"):
                    c = parse_class(z.read(n))
                    if c:
                        out[c["name"]] = c
    return out


def resolves(target, kind, owner, name, desc, seen=None):
    """True if found, False if missing, None if the lookup left JNA for a JDK type that might declare it."""
    seen = seen or set()
    c = target.get(owner)
    if c is None or owner in seen:
        return None if c is None else False
    seen.add(owner)
    if (name, desc) in c["members"][kind]:
        return True
    if name == "<init>":
        return False
    unsure = False
    for parent in ([c["super"]] if c["super"] else []) + c["ifaces"]:
        if parent == "java/lang/Object":
            if kind == "method" and name in OBJECT_METHODS:
                return True
            continue
        r = resolves(target, kind, parent, name, desc, seen)
        if r:
            return True
        unsure = unsure or r is None
    return None if unsure else False


def cmd_refs(jna_jar, consumers):
    target = load_jars([jna_jar])
    failed = False
    for path in consumers:
        own = load_jars([path])
        missing = set()
        for c in own.values():
            for cl in c["classes"]:
                if cl.startswith(PREFIX) and cl not in target and cl not in own:
                    missing.add(f"class  {cl}")
            for kind, owner, name, desc in c["refs"]:
                if not owner.startswith(PREFIX) or owner in own:
                    continue
                if owner not in target:
                    missing.add(f"class  {owner}")
                elif resolves(target, kind, owner, name, desc) is False:
                    missing.add(f"{kind:6} {owner}.{name}{desc}")
        print(f"{path}: {'ok' if not missing else f'{len(missing)} missing'}")
        for m in sorted(missing):
            print(f"    {m}")
        failed = failed or bool(missing)
    return 1 if failed else 0


def cmd_api(jna_jar, old_jars):
    target = load_jars([jna_jar])
    for path in old_jars:
        gone = []
        for name, c in sorted(load_jars([path]).items()):
            if not c["access"] & 0x1:
                continue
            if name not in target:
                gone.append(f"class  {name}")
                continue
            for kind in ("field", "method"):
                for (mname, desc), acc in c["members"][kind].items():
                    if acc & 0x5 and mname != "<clinit>" and resolves(target, kind, name, mname, desc) is False:
                        gone.append(f"{kind:6} {name}.{mname}{desc}")
        print(f"{path}: {len(gone)} public/protected members not in {jna_jar}")
        for g in gone:
            print(f"    {g}")
    return 0


def main(argv):
    if len(argv) < 3 or argv[0] not in ("refs", "api"):
        print(__doc__, file=sys.stderr)
        return 2
    return (cmd_refs if argv[0] == "refs" else cmd_api)(argv[1], argv[2:])


sys.exit(main(sys.argv[1:]))
