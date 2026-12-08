"""Index the reflected types of the installed UE 4.17 engine: name -> (kind, module, include).

  python -I tools/ue/engine_index.py > work/ue/engine_index.json

Only runtime modules count (the game module may depend on them). The include is what a module
that depends on it writes: the header path under Public/ or Classes/.
"""
import json
import os
import re
import sys

UE = os.environ.get("UE4_ROOT", r"C:\Program Files\Epic Games\UE_4.17")
ROOTS = [os.path.join(UE, "Engine", "Source", "Runtime")]
DECL = re.compile(r"^\s*(UCLASS|USTRUCT|UENUM|UINTERFACE)\s*\(", re.M)
NAME = re.compile(r"\b(class|struct|enum\s+class|enum|namespace)\s+(?:\w+_API\s+)?(\w+)")


def scan(path, module, include, out):
    try:
        text = open(path, encoding="utf-8", errors="replace").read()
    except OSError:
        return
    for m in DECL.finditer(text):
        tail = text[m.end():m.end() + 400]
        # skip the macro's own parentheses
        depth, i = 1, 0
        while i < len(tail) and depth:
            depth += {"(": 1, ")": -1}.get(tail[i], 0)
            i += 1
        n = NAME.search(tail, i)
        if not n:
            continue
        kind, name = n.group(1), n.group(2)
        macro = m.group(1)
        entry = {"module": module, "include": include}
        if macro == "UCLASS" and re.search(r"\bconst\b", tail[:i]):
            entry["const"] = True  # UCLASS(const): UHT passes it as const T* in function parameters
        if macro == "UINTERFACE":
            kind = "interface"
        elif macro == "UENUM":
            # namespace E { enum Type }, enum class E, or a plain enum E
            entry["form"] = {"namespace": "namespace", "enum class": "class"}.get(re.sub(r"\s+", " ", kind), "plain")
            kind = "enum"
        entry["kind"] = kind
        out.setdefault(name, entry)


def main():
    out = {}
    for root in ROOTS:
        for base, dirs, files in os.walk(root):
            rel = os.path.relpath(base, root).split(os.sep)
            module = rel[0]
            for sub in ("Public", "Classes"):
                if sub in rel:
                    inc_base = rel[rel.index(sub) + 1:]
                    break
            else:
                continue  # Private headers are not includable
            for f in files:
                if f.endswith(".h"):
                    scan(os.path.join(base, f), module, "/".join(inc_base + [f]), out)
    json.dump(out, sys.stdout, indent=0, sort_keys=True)
    print(f"{len(out)} types", file=sys.stderr)


if __name__ == "__main__":
    main()
