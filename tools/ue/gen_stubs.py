"""Generate the ShooterGame stub module for the UE 4.17 editor from the loader's SDK dump.

  python -I tools/ue/engine_index.py > work/ue/engine_index.json      # once per engine install
  python -I tools/ue/gen_stubs.py work/sdk/sdk.txt work/ue/engine_index.json [work/ue/scan_all/placeholders.json]

The optional third file (tools/ue/arkexport `classes` over ShooterGame/Content/) tells which components the
game's C++ constructors make (SceneRoot + StructureMesh of a structure, ShooterCharacterMovement instead of the
stock movement of a character...): the stubs then make the same ones, under the same names and classes, or
blueprints saved against them do not load in the game.

Writes tools/ue/ShooterGame/Source/ShooterGame/Public/ShooterGame{Enums,Structs,Classes}.h:
every /Script/ShooterGame enum, struct and class of ARK Mobile with its properties and its
blueprint-visible functions (empty bodies). The editor then knows the game's types by the same
names, so blueprints made against them load in the game, where the real classes live.

What the dump or stock UE 4.17 cannot express is left out and counted in the summary: delegates,
types that exist only in ARK's modified engine, names that clash with an engine parent.
"""
import json
import keyword
import os
import re
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "ShooterGame", "Source", "ShooterGame")
GAME = "/Script/ShooterGame."
CAT = 'Category = "ARK"'

# components the stock UE 4.17 constructors make (name -> class), by the engine class that makes them
STOCK_SUBOBJECTS = {
    "Character": {"CollisionCylinder": "CapsuleComponent", "CharMoveComp": "CharacterMovementComponent",
                  "CharacterMesh0": "SkeletalMeshComponent"},
    "PlayerCameraManager": {"TransformComponent0": "SceneComponent"},
    "Brush": {"BrushComponent0": "BrushComponent"},
    "StaticMeshActor": {"StaticMeshComponent0": "StaticMeshComponent"},
    "SkeletalMeshActor": {"SkeletalMeshComponent0": "SkeletalMeshComponent"},
    "Emitter": {"ParticleSystemComponent0": "ParticleSystemComponent"},
    "AmbientSound": {"AudioComponent0": "AudioComponent"},
    "Controller": {"TransformComponent0": "SceneComponent"},
    "DestructibleActor": {"DestructibleComponent0": "DestructibleComponent"},
}

# engine structs blueprints can use (others are not BlueprintType or not known to be)
BP_STRUCTS = {"FVector", "FRotator", "FVector2D", "FLinearColor", "FColor", "FTransform", "FHitResult"}
SKIP_STRUCT_SUPERS = {"FTickFunction"}  # abstract (ExecuteTick): a stub cannot derive from it
CPP_KEYWORDS = {"default", "class", "struct", "enum", "new", "delete", "this", "operator", "template",
                "typename", "namespace", "public", "private", "protected", "virtual", "auto", "register",
                "union", "signed", "unsigned", "short", "long", "char", "int", "float", "double", "void",
                "bool", "const", "static", "friend", "inline", "explicit", "export", "goto", "case",
                "switch", "break", "continue", "return", "do", "while", "for", "if", "else", "try",
                "catch", "throw", "true", "false", "nullptr", "sizeof", "typedef", "using", "volatile",
                "mutable", "extern", "asm", "Type"}

# ---------------------------------------------------------------- parse the dump
HEAD = re.compile(r"^(class|struct|enum) (\w+)(?: : (\w+))? \{\s*// (\S+?)(?:, size (0x[0-9a-f]+))?$")
PROP = re.compile(r"^\s+0x[0-9a-f]+\s+(.+?)\s+(\w+)(?:\[(\d+)\])?;\s*// size 0x[0-9a-f]+(?:\s+\(mask 0x([0-9a-f]+)\))?")
FUNC = re.compile(r"^\s+fn (.+?) (\w+)\((.*)\)( const)?;\s*//\s*(.*?)\s*params")
EVAL = re.compile(r"^\s+(\S+) = (-?\d+),")


class T:
    def __init__(self, kind, name, sup, path):
        self.kind, self.name, self.sup, self.path = kind, name, sup, path
        self.props, self.funcs, self.values = [], [], []

    @property
    def game(self):
        return self.path.startswith(GAME)


def split_params(s):
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch == "<":
            depth += 1
        elif ch == ">":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def parse(path):
    types, cur = {}, None
    for line in open(path, encoding="utf-8"):
        line = line.rstrip("\n")
        m = HEAD.match(line)
        if m:
            cur = T(m.group(1), m.group(2), m.group(3), m.group(4))
            # the game's own types win over same-named ones elsewhere
            if cur.name not in types or cur.game:
                types[cur.name] = cur
            continue
        if cur is None:
            continue
        if line.startswith("};"):
            cur = None
            continue
        if cur.kind == "enum":
            m = EVAL.match(line)
            if m:
                cur.values.append((m.group(1), int(m.group(2))))
            continue
        m = FUNC.match(line)
        if m:
            params = []
            for p in split_params(m.group(3)):
                out = p.startswith("out ")
                p = p[4:] if out else p
                pt, _, pn = p.rpartition(" ")
                params.append((pt.strip(), pn, out))
            cur.funcs.append({"ret": m.group(1), "name": m.group(2), "params": params,
                              "const": bool(m.group(4)), "flags": m.group(5).split()})
            continue
        m = PROP.match(line)
        if m:
            cur.props.append({"type": m.group(1), "name": m.group(2),
                              "dim": int(m.group(3)) if m.group(3) else 1,
                              "mask": int(m.group(4), 16) if m.group(4) else None})
    return types


# ---------------------------------------------------------------- type model
class Gen:
    def __init__(self, types, engine, scan=None):
        self.t, self.e = types, engine
        self.comp = self.load_components(scan) if scan else {}
        self.emitted = {}     # class -> property names written
        self.ctors = []       # constructor definitions for ShooterGameComponents.cpp
        self.includes, self.modules = set(), {"Core", "CoreUObject", "Engine", "GameplayTasks"}  # GameplayTasks: for AAIController
        self.fwd = set()
        self.stats = defaultdict(int)
        self.enum_form = {}   # game enum -> "plain" | "namespace" | "class"
        self.class_enums = set()
        for ty in types.values():
            if ty.kind in ("class", "struct"):
                for p in ty.props:
                    m = re.match(r"^enum (\w+)$", p["type"])
                    if m:
                        self.class_enums.add(m.group(1))
        for ty in types.values():
            if ty.kind == "enum" and ty.game:
                if ty.name in self.class_enums:
                    self.enum_form[ty.name] = "class"
                elif any("::" in n for n, _ in ty.values):
                    self.enum_form[ty.name] = "namespace"
                else:
                    self.enum_form[ty.name] = "plain"
        self.skip = set()  # game types not generated (clash with the engine)
        for ty in types.values():
            if ty.game and ty.kind != "enum" and self.cpp_name(ty.name) in engine:
                self.skip.add(ty.name)
            if ty.game and ty.kind == "enum" and ty.name in engine:
                self.skip.add(ty.name)

    def load_components(self, path):
        """Native class -> components its constructor makes, from the game's blueprints derived from it."""
        from collections import Counter
        classes = json.load(open(path, encoding="utf-8"))["classes"]
        by = {c["path"] + "." + c["class"]: c for c in classes}
        groups = defaultdict(list)
        for c in classes:
            n, guard = c, 0
            while n["parent"] in by and guard < 64:
                n, guard = by[n["parent"]], guard + 1
            if n["parent"].startswith(GAME):
                groups[n["parent"][len(GAME):]].append(c)
        out = {}
        for native, cs in groups.items():
            common = None
            for c in cs:
                subs = {k: v["class"] for k, v in c.get("subobjects", {}).items()}
                common = subs if common is None else {k: v for k, v in common.items() if subs.get(k) == v}
            if not common:
                continue
            attach = {}
            for k in common:
                cnt = Counter(c["subobjects"][k].get("attach") for c in cs if c["subobjects"][k].get("attach"))
                if cnt:
                    attach[k] = cnt.most_common(1)[0][0]
            pc = Counter((p, sub) for c in cs for p, sub in c.get("componentProps", {}).items())
            props = {p: sub for (p, sub), n in pc.items() if n == len(cs) and sub in common}
            out[native] = {"subs": common, "attach": attach, "props": props}
        return out

    def made_by_parents(self, name):
        """Components the constructors above `name` make: name -> class."""
        made = {}
        for anc in reversed(self.chain(name)[1:]):
            made.update(STOCK_SUBOBJECTS.get(anc, {}))
            if self.generated(anc):
                made.update(self.comp.get(anc, {}).get("subs", {}))
        return made

    def root_of(self, name):
        for anc in self.chain(name):
            r = self.comp.get(anc, {}).get("props", {}).get("RootComponent")
            if r:
                return r
        return None

    def ctor(self, ty):
        """Constructor making the components the game's constructor makes, or None."""
        data = self.comp.get(ty.name)
        if not data:
            return None
        cpp = self.cpp_name(ty.name)
        above = self.made_by_parents(ty.name)
        overrides, new = [], []
        for k, cls in sorted(data["subs"].items()):
            if k in above:
                if above[k] != cls and cls in self.chain(cls) and above[k] in self.chain(cls):
                    c = self.obj(cls, need_complete=True)
                    if c != "UObject":
                        overrides.append('.SetDefaultSubobjectClass<%s>(TEXT("%s"))' % (c, k))
                continue
            c = self.obj(cls, need_complete=True)
            if c == "UObject" or "ActorComponent" not in self.chain(cls):
                self.stats["components: class not in stock UE 4.17"] += 1
                continue
            new.append((k, cls, c))
        if not overrides and not new:
            return None
        body = []
        local = {k: "C_" + re.sub(r"\W", "_", k) for k, _, _ in new}
        for k, cls, c in new:
            # a stock parent may already make it (STOCK_SUBOBJECTS is not complete): then use that one
            e = "E" + local[k][1:]
            body.append('\tUObject* %s = GetDefaultSubobjectByName(TEXT("%s"));' % (e, k))
            body.append('\t%s* %s = %s ? Cast<%s>(%s) : CreateDefaultSubobject<%s>(TEXT("%s"));'
                        % (c, local[k], e, c, e, c, k))
            self.stats["components"] += 1
        is_actor = self.is_actor(ty.name)
        root = self.root_of(ty.name)
        if is_actor and root in local:
            body.append("\tif (%s) RootComponent = %s;" % (local[root], local[root]))
        for k, cls, c in new:
            if not is_actor or k == root or "SceneComponent" not in self.chain(cls):
                continue
            parent = data["attach"].get(k) or root
            if not parent:
                continue
            ref = local.get(parent) or 'Cast<USceneComponent>(GetDefaultSubobjectByName(TEXT("%s")))' % parent
            body.append("\tif (%s) %s->SetupAttachment(%s);" % (local[k], local[k], ref))
        # the class's own pointers to them (MyStaticMesh = StructureMesh)
        for prop, k in sorted(data["props"].items()):
            if k not in local or prop == "RootComponent":
                continue
            owner = next((a for a in self.chain(ty.name) if prop in self.emitted.get(a, {})), None)
            if owner is None:
                continue
            ptype = self.emitted[owner][prop]
            m = re.match(r"^(\w+)\*$", ptype)
            if m and m.group(1) in self.chain(dict((k2, c2) for k2, c2, _ in new)[k]):
                body.append("\tif (%s) %s = %s;" % (local[k], prop, local[k]))
        init = "Super(ObjectInitializer%s)" % "".join(overrides)
        self.ctors.append("%s::%s(const FObjectInitializer& ObjectInitializer) : %s\n{\n%s\n}\n"
                          % (cpp, cpp, init, "\n".join(body)))
        return "\t%s(const FObjectInitializer& ObjectInitializer);" % cpp

    def chain(self, name):
        seen = []
        while name and name in self.t and name not in seen:
            seen.append(name)
            name = self.t[name].sup
        return seen

    def is_actor(self, name):
        return "Actor" in self.chain(name)

    def is_const_class(self, cpp):
        """UCLASS(const) (inherited): UHT passes such objects as const T* in function parameters."""
        name = cpp[1:]
        for anc in [name] + self.chain(name)[1:]:
            info = self.e.get(self.cpp_name(anc) or "")
            if info and info.get("const"):
                return True
        info = self.e.get(cpp)
        return bool(info and info.get("const"))

    def param_type(self, ctype):
        """A property type as UHT spells it in function thunks: raw enums, const for const classes."""
        m = re.match(r"^TEnumAsByte<(.+)>$", ctype)
        if m:
            return m.group(1)
        m = re.match(r"^([UA]\w+)\*$", ctype)
        if m and self.is_const_class(m.group(1)):
            return "const " + ctype
        return ctype

    def is_interface(self, name):
        return "Interface" in self.chain(name)[1:]

    def cpp_name(self, name):
        ty = self.t.get(name)
        if ty is None:
            return None
        if ty.kind == "struct":
            return "F" + name
        if ty.kind == "enum":
            return name
        return ("A" if self.is_actor(name) else "U") + name

    def generated(self, name):
        ty = self.t.get(name)
        return ty is not None and ty.game and name not in self.skip

    def engine_has(self, cpp):
        return cpp in self.e

    def use_engine(self, cpp, need_complete):
        info = self.e[cpp]
        if info["module"] not in ("Core", "CoreUObject"):
            self.modules.add(info["module"])
            if need_complete:
                self.includes.add(info["include"])
        if not need_complete and info["kind"] in ("class", "interface"):
            self.fwd.add(cpp)

    def obj(self, name, need_complete=False):
        """C++ class name for an object reference, falling back to UObject."""
        if name in ("?", "Object"):
            return "UObject"
        cpp = self.cpp_name(name)
        if cpp and self.generated(name):
            return cpp
        if cpp and self.engine_has(cpp):
            self.use_engine(cpp, need_complete)
            return cpp
        for anc in self.chain(name)[1:]:  # nearest ancestor the stock engine has
            a = self.cpp_name(anc)
            if self.generated(anc):
                return a
            if a and self.engine_has(a):
                self.use_engine(a, need_complete)
                return a
        return "UObject"

    def enum_type(self, name, as_byte):
        """C++ type of an enum property, or None."""
        if self.generated(name):
            form = self.enum_form[name]
            if as_byte:
                if form == "class":
                    return None
                return "TEnumAsByte<%s>" % (name + "::Type" if form == "namespace" else name)
            return name if form == "class" else None
        info = self.e.get(name)
        if info and info["kind"] == "enum":
            self.use_engine(name, True)
            if as_byte:
                if info.get("form") == "class":
                    return None
                return "TEnumAsByte<%s>" % (name + "::Type" if info.get("form") == "namespace" else name)
            return name if info.get("form") == "class" else None
        return None

    # returns (cpp, blueprint_ok) or None
    def cpp(self, t, in_container=False):
        simple = {"bool": True, "float": True, "int32": True, "uint8": True, "FString": True,
                  "FName": True, "FText": True, "double": False, "int8": False, "int16": False,
                  "int64": False, "uint16": False, "uint32": False, "uint64": False}
        if t in simple:
            return t, simple[t]
        m = re.match(r"^(\w+)\*$", t)
        if m:
            return self.obj(m.group(1)) + "*", True
        m = re.match(r"^struct (\w+)$", t)
        if m:
            n = m.group(1)
            cpp = "F" + n
            if self.generated(n):
                return cpp, True
            if self.engine_has(cpp) and self.e[cpp]["kind"] == "struct":
                self.use_engine(cpp, True)
                return cpp, cpp in BP_STRUCTS
            return None
        m = re.match(r"^enum (\w+) \(uint8\)$", t)
        if m:
            e = self.enum_type(m.group(1), True)
            if e is None:
                return "uint8", False
            return e, self.generated(m.group(1))
        m = re.match(r"^enum (\w+)$", t)
        if m:
            e = self.enum_type(m.group(1), False)
            return (e, self.generated(m.group(1))) if e else None
        m = re.match(r"^(TArray|TSet)<(.+)>$", t)
        if m:
            if in_container:
                return None
            inner = self.cpp(m.group(2), True)
            if not inner:
                return None
            return "%s<%s>" % (m.group(1), inner[0]), inner[1] and m.group(1) == "TArray"
        m = re.match(r"^TMap<(.+)>$", t)
        if m:
            kv = split_params(m.group(1))
            if in_container or len(kv) != 2:
                return None
            k, v = self.cpp(kv[0], True), self.cpp(kv[1], True)
            if not k or not v:
                return None
            return "TMap<%s, %s>" % (k[0], v[0]), False
        m = re.match(r"^(TSubclassOf|TAssetSubclassOf|TAssetPtr|TWeakObjectPtr|TLazyObjectPtr)<(.+)>$", t)
        if m:
            return "%s<%s>" % (m.group(1), self.obj(m.group(2))), m.group(1) == "TSubclassOf"
        return None  # delegates, interfaces, unknown

    # ---------------------------------------------------------------- members
    def ancestor_members(self, name):
        props, funcs = set(), set()
        for anc in self.chain(name)[1:]:
            ty = self.t[anc]
            props.update(p["name"] for p in ty.props)
            funcs.update(f["name"] for f in ty.funcs)
        return props, funcs

    def prop_lines(self, ty, owner_props):
        lines = []
        for p in ty.props:
            if p["name"] in owner_props:
                self.stats["props: name taken by a parent"] += 1
                continue
            if p["type"] == "bool" and p["mask"] not in (None, 0xFF):
                decl, bp = "uint32 %s : 1;" % p["name"], True
            else:
                c = self.cpp(p["type"])
                if c is None:
                    self.stats["props: type not in stock UE 4.17 / not supported"] += 1
                    continue
                decl, bp = "%s %s%s;" % (c[0], p["name"], "[%d]" % p["dim"] if p["dim"] > 1 else ""), c[1]
                if p["dim"] > 1:
                    bp = False
            spec = "EditAnywhere, BlueprintReadWrite, " + CAT if bp else "EditAnywhere, " + CAT
            lines.append("\tUPROPERTY(%s)\n\t%s" % (spec, decl))
            self.emitted.setdefault(ty.name, {})[p["name"]] = p["type"]
            self.stats["props"] += 1
        return lines

    def func_lines(self, ty, taken_names, member_names):
        lines = []
        for f in ty.funcs:
            flags = f["flags"]
            event, callable_, static = "event" in flags, "callable" in flags, "static" in flags
            if not event and not callable_:
                continue  # not visible to blueprints
            if f["name"] in taken_names:
                self.stats["functions: name taken by a parent or a property"] += 1
                continue
            if f["name"].startswith("ExecuteUbergraph"):
                continue
            ok, params = True, []
            used = set()
            for pt, pn, out in f["params"]:
                c = self.cpp(pt)
                if c is None or not c[1]:
                    ok = False
                    break
                name = pn
                if name in member_names or name in CPP_KEYWORDS or keyword.iskeyword(name) or name in used \
                        or name == f["name"] or self.cpp_name(name) or name in self.t:
                    name = "In" + name
                used.add(name)
                ctype = c[0] if out else self.param_type(c[0])
                if out:
                    params.append("%s& %s" % (ctype, name))
                elif re.match(r"^(F\w+|TArray<.*>)$", ctype) and ctype not in ("FName",):
                    params.append("const %s& %s" % (ctype, name))
                else:
                    params.append("%s %s" % (ctype, name))
            ret = "void"
            if ok and f["ret"] != "void":
                c = self.cpp(f["ret"])
                if c is None or not c[1]:
                    ok = False
                else:
                    ret = self.param_type(c[0])
            if not ok:
                self.stats["functions: parameter type not usable in blueprints"] += 1
                continue
            if event and static:
                continue
            spec = []
            if event:
                spec.append("BlueprintImplementableEvent")
            if callable_:
                spec.append("BlueprintCallable")
            spec.append(CAT)
            sig = "%s%s %s(%s)%s" % ("static " if static else "", ret, f["name"], ", ".join(params),
                                     " const" if f["const"] and not static else "")
            body = ";" if event else (" { }" if ret == "void" else " { return {}; }")
            lines.append("\tUFUNCTION(%s)\n\t%s%s" % (", ".join(spec), sig, body))
            self.stats["functions"] += 1
        return lines

    # ---------------------------------------------------------------- output
    def run(self):
        self.ctors = []
        self.stats = defaultdict(int)
        self.interfaces = []
        game = [ty for ty in self.t.values() if ty.game and ty.name not in self.skip]
        self.stats["skipped: name exists in the stock engine"] = len(self.skip)
        enums = sorted((ty for ty in game if ty.kind == "enum"), key=lambda x: x.name)
        structs = self.order([ty for ty in game if ty.kind == "struct"])
        classes = self.order([ty for ty in game if ty.kind == "class"])

        # ---- enums
        e_out = []
        for ty in enums:
            form = self.enum_form[ty.name]
            vals = [(n.split("::")[-1], v) for n, v in ty.values]
            if vals and vals[-1][0].endswith("MAX"):
                vals = vals[:-1]
            body = ",\n".join("\t\t%s = %d" % (n, v) for n, v in vals)
            if form == "class":
                base = "uint8" if all(0 <= v < 256 for _, v in vals) else "int32"
                bp = "BlueprintType" if base == "uint8" else ""
                e_out.append("UENUM(%s)\nenum class %s : %s\n{\n%s\n};\n" % (bp, ty.name, base, body.replace("\t\t", "\t")))
            elif form == "namespace":
                e_out.append("UENUM(BlueprintType)\nnamespace %s\n{\n\tenum Type\n\t{\n%s\n\t};\n}\n" % (ty.name, body))
            else:
                e_out.append("UENUM(BlueprintType)\nenum %s\n{\n%s\n};\n" % (ty.name, body.replace("\t\t", "\t")))
            self.stats["enums"] += 1

        # ---- structs
        s_out = []
        for ty in structs:
            sup = ""
            if ty.sup:
                if self.generated(ty.sup):
                    sup = " : public F" + ty.sup
                elif self.engine_has("F" + ty.sup) and "F" + ty.sup not in SKIP_STRUCT_SUPERS:
                    self.use_engine("F" + ty.sup, True)
                    sup = " : public F" + ty.sup
            parent_props, _ = self.ancestor_members(ty.name)
            body = self.prop_lines(ty, parent_props)
            s_out.append("USTRUCT(BlueprintType)\nstruct F%s%s\n{\n\tGENERATED_BODY()\n\n%s\n};\n"
                         % (ty.name, sup, "\n\n".join(body)))
            self.stats["structs"] += 1

        # ---- classes
        c_out = []
        for ty in classes:
            cpp = self.cpp_name(ty.name)
            if self.is_interface(ty.name):
                self.interfaces.append(ty.name)  # one per header: UHT 4.17 redefines a global macro per interface
                self.stats["interfaces"] += 1
                continue
            sup = self.obj(ty.sup, need_complete=True) if ty.sup else "UObject"
            parent_props, parent_funcs = self.ancestor_members(ty.name)
            own_props = {p["name"] for p in ty.props}
            body = self.prop_lines(ty, parent_props)
            funcs = self.func_lines(ty, parent_funcs | parent_props | own_props, parent_props | own_props)
            ctor = self.ctor(ty)
            if ctor:
                body = [ctor] + body
            spec = "Blueprintable, BlueprintType"
            if "ActorComponent" in self.chain(ty.name):
                spec += ", meta = (BlueprintSpawnableComponent)"
            c_out.append("UCLASS(%s)\nclass %s : public %s\n{\n\tGENERATED_BODY()\npublic:\n%s\n};\n"
                         % (spec, cpp, sup, "\n\n".join(body + funcs)))
            self.stats["classes"] += 1

        fwd_game = sorted(self.cpp_name(ty.name) for ty in classes if not self.is_interface(ty.name))
        self.write("ShooterGameEnums.h", [], "", e_out)
        self.write("ShooterGameStructs.h", ["ShooterGameEnums.h"], self.fwd_block(fwd_game), s_out)
        idir = os.path.join(OUT, "Public", "Interfaces")
        if os.path.isdir(idir):
            for f in os.listdir(idir):
                os.remove(os.path.join(idir, f))
        os.makedirs(idir, exist_ok=True)
        for n in self.interfaces:
            sup = self.t[n].sup
            base = "U" + sup if self.generated(sup) and self.is_interface(sup) else "UInterface"
            pre = '#include "Interfaces/%s.h"\n' % sup if base != "UInterface" else ""
            with open(os.path.join(idir, n + ".h"), "w", encoding="utf-8", newline="\n") as f:
                f.write("// Generated by tools/ue/gen_stubs.py. Do not edit.\n#pragma once\n\n"
                        '#include "CoreMinimal.h"\n#include "UObject/Interface.h"\n%s#include "%s.generated.h"\n\n'
                        "UINTERFACE(Blueprintable)\nclass U%s : public %s\n{\n\tGENERATED_UINTERFACE_BODY()\n};\n\n"
                        "class I%s\n{\n\tGENERATED_IINTERFACE_BODY()\n};\n" % (pre, n, n, base, n))
        self.write("ShooterGameClasses.h", ["ShooterGameStructs.h"] + ["Interfaces/%s.h" % n for n in self.interfaces],
                   "", c_out)
        with open(os.path.join(OUT, "Private", "ShooterGameComponents.cpp"), "w", encoding="utf-8", newline="\n") as f:
            f.write('// Generated by tools/ue/gen_stubs.py. Do not edit.\n'
                    '// Components the game\'s constructors make, so blueprints saved against the stubs load in the game.\n'
                    '#include "ShooterGameClasses.h"\n\n' + "\n".join(self.ctors))
        cpp = os.path.join(OUT, "Private", "ShooterGameInterfaces.cpp")
        with open(cpp, "w", encoding="utf-8", newline="\n") as f:
            f.write('// Generated by tools/ue/gen_stubs.py. Do not edit.\n#include "ShooterGameClasses.h"\n\n')
            for n in self.interfaces:
                f.write("U%s::U%s(const FObjectInitializer& ObjectInitializer) : Super(ObjectInitializer) {}\n" % (n, n))
        return self.stats

    def fwd_block(self, game):
        names = sorted(set(game) | self.fwd)
        return "".join("class %s;\n" % n for n in names) + "\n"

    def order(self, items):
        """Parents (and, for structs, member structs) first."""
        by = {ty.name: ty for ty in items}
        done, out = set(), []

        def deps(ty):
            d = [ty.sup] if ty.sup in by else []
            if ty.kind == "struct":
                for p in ty.props:
                    for n in re.findall(r"struct (\w+)", p["type"]):
                        if n in by and n != ty.name:
                            d.append(n)
            return d

        def visit(ty, stack):
            if ty.name in done or ty.name in stack:
                return
            stack.add(ty.name)
            for d in deps(ty):
                visit(by[d], stack)
            done.add(ty.name)
            out.append(ty)

        for ty in sorted(items, key=lambda x: x.name):
            visit(ty, set())
        return out

    def write(self, fname, local_includes, pre, blocks):
        inc = ["CoreMinimal.h", "UObject/Object.h", "UObject/Interface.h"]
        inc += sorted(self.includes) if fname != "ShooterGameEnums.h" else sorted(
            i for i in self.includes)  # enums may use engine enums too
        inc += local_includes
        head = ("// Generated by tools/ue/gen_stubs.py from the ArkModLoader SDK dump. Do not edit.\n"
                "#pragma once\n\n" + "".join('#include "%s"\n' % i for i in dict.fromkeys(inc))
                + '#include "%s"\n\n' % fname.replace(".h", ".generated.h"))
        path = os.path.join(OUT, "Public", fname)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(head + pre + "\n".join(blocks))


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    types = parse(sys.argv[1])
    engine = json.load(open(sys.argv[2], encoding="utf-8"))
    g = Gen(types, engine, sys.argv[3] if len(sys.argv) == 4 else None)
    # two passes: the first collects engine includes/modules that headers written earlier need
    g.run()
    stats = g.run()
    build = os.path.join(OUT, "ShooterGame.Build.cs")
    text = open(build, encoding="utf-8").read()
    mods = ", ".join('"%s"' % m for m in sorted(g.modules))
    text = re.sub(r"PublicDependencyModuleNames\.AddRange\(new string\[\] \{[^}]*\}\);",
                  "PublicDependencyModuleNames.AddRange(new string[] { %s });" % mods, text)
    open(build, "w", encoding="utf-8", newline="\n").write(text)
    for k in sorted(stats):
        print("%-55s %d" % (k, stats[k]))
    print("modules:", mods)


if __name__ == "__main__":
    main()
