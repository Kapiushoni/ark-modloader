// arkdevkit (tools/ue/arkexport): ARK Mobile Dev Kit tool on CUE4Parse (the library behind FModel).
//
// For modders (ArkDevKit, see tools/ue/devkit/README.md):
//   arkdevkit setup [--force]           editor stand-ins of every game blueprint + icons, read from Game\*.obb
//   arkdevkit build <ModFolder>         cook Content/Mods/<ModFolder>, pack it, add ModSources\<ModFolder> (mod.json,
//                                       scripts) -> Mods\<id>\ ready to copy to ArkMods
//   options: --game <dir with .obb/.pak>  --project <dir with ShooterGame.uproject>  --ue <UE 4.17 folder>
//            --sources <dir>  --out <dir>
//   (defaults: the Dev Kit folders around the program)
//
// Research (game files in <dir>: .obb as the game ships them, or .pak):
//   arkdevkit <dir> list    <path prefix>              game paths, e.g. ShooterGame/Content/PrimalEarth/Dinos/Dodo
//   arkdevkit <dir> json    <package>                  every export of a package with its properties
//   arkdevkit <dir> export  <path prefix> <out dir>    textures -> .png, meshes -> .glb, the rest -> .json
//   arkdevkit <dir> classes <path prefix>[,prefix..] <out dir>
//       blueprint classes (with parent chain, defaults, components) -> <out>/placeholders.json, their textures -> png
using System.IO.Compression;
using System.Security.Cryptography;
using CUE4Parse.FileProvider;
using CUE4Parse.UE4.Assets.Exports;
using CUE4Parse.UE4.Assets.Exports.Texture;
using CUE4Parse.UE4.Assets.Exports.StaticMesh;
using CUE4Parse.UE4.Assets.Exports.SkeletalMesh;
using CUE4Parse.UE4.Versions;
using CUE4Parse_Conversion;
using CUE4Parse_Conversion.Exporters;
using CUE4Parse_Conversion.Options;
using CUE4Parse.UE4.Assets;
using Newtonsoft.Json;
using Newtonsoft.Json.Linq;
using Serilog;

Log.Logger = new LoggerConfiguration().MinimumLevel.Warning()
    .WriteTo.Console(standardErrorFromLevel: Serilog.Events.LogEventLevel.Verbose).CreateLogger();
Console.OutputEncoding = System.Text.Encoding.UTF8;

// Dev Kit layout: <kit>\Tools\arkdevkit\arkdevkit.exe, <kit>\Game, <kit>\ShooterGame, <kit>\Mods
string kit = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", ".."));
var opts = new Dictionary<string, string>();
var pos = new List<string>();
for (int i = 0; i < args.Length; i++) {
    if (args[i].StartsWith("--")) {
        string k = args[i][2..];
        if (k is "force" or "no-cook") opts[k] = "1";
        else if (i + 1 < args.Length) opts[k] = args[++i];
    } else pos.Add(args[i]);
}
string Opt(string k, string def) => opts.TryGetValue(k, out var v) ? Path.GetFullPath(v) : def;

DefaultFileProvider provider = null!;
if (pos.Count >= 1 && pos[0] is "setup" or "build") {
    try {
        return pos[0] == "setup" ? Setup() : Build(pos.Count > 1 ? pos[1] : "");
    } catch (Exception ex) {
        Console.Error.WriteLine("error: " + ex.Message);
        return 1;
    }
}
if (pos.Count < 3) {
    Console.Error.WriteLine("usage: arkdevkit setup | build <ModFolder> | <game dir> list|json|export|classes <path> [out dir]");
    return 1;
}
OpenGame(pos[0]);
string cmd = pos[1], arg = pos[2];
switch (cmd) {
    case "list":
        foreach (var f in Packages(arg)) Console.WriteLine(f);
        return 0;
    case "json":
        Console.WriteLine(JsonConvert.SerializeObject(provider.LoadPackage(Norm(arg)).GetExports(), Formatting.Indented));
        return 0;
    case "export":
        if (pos.Count < 4) { Console.Error.WriteLine("export needs an output dir"); return 1; }
        return Export(arg, pos[3]);
    case "classes":
        if (pos.Count < 4) { Console.Error.WriteLine("classes needs an output dir"); return 1; }
        return Classes(arg.Split(','), pos[3]);
}
Console.Error.WriteLine("unknown command " + cmd);
return 1;

// ---------------------------------------------------------------- game files
// The game ships its paks inside .obb files (zip archives, stored): they are read in place.
void OpenGame(string dir) {
    if (!Directory.Exists(dir)) throw new Exception("no folder " + dir);
    provider = new DefaultFileProvider(dir, SearchOption.TopDirectoryOnly,
        new VersionContainer(Enum.Parse<EGame>(Environment.GetEnvironmentVariable("ARKEXPORT_GAME") ?? "GAME_UE4_17")),
        StringComparer.OrdinalIgnoreCase);
    provider.Initialize();
    foreach (var obb in Directory.GetFiles(dir, "*.obb"))
        foreach (var (name, offset, size) in StoredZipEntries(obb))
            if (name.EndsWith(".pak", StringComparison.OrdinalIgnoreCase)) {
                var fs = new FileStream(obb, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16);
                provider.RegisterVfs(Path.GetFileName(name), new Stream[] { new SubStream(fs, offset, size) }, null!);
            }
    provider.Mount();
    if (provider.Files.Count == 0) throw new Exception("no game files in " + dir + " (put main.obb and patch.obb there)");
}

// (name, data offset, size) of the stored (not compressed) entries of a zip
IEnumerable<(string, long, long)> StoredZipEntries(string zip) {
    using var f = File.OpenRead(zip);
    using var r = new BinaryReader(f);
    long eocd = -1;
    for (long p = f.Length - 22; p >= Math.Max(0, f.Length - 65557); p--) {
        f.Position = p;
        if (r.ReadUInt32() == 0x06054b50) { eocd = p; break; }
    }
    if (eocd < 0) yield break;
    f.Position = eocd + 10;
    int count = r.ReadUInt16();
    r.ReadUInt32();
    long cd = r.ReadUInt32();
    var list = new List<(string, long, long, int)>();
    f.Position = cd;
    for (int i = 0; i < count; i++) {
        if (r.ReadUInt32() != 0x02014b50) break;
        f.Position += 6;
        int method = r.ReadUInt16();
        f.Position += 8;
        long csize = r.ReadUInt32();
        r.ReadUInt32();
        int nlen = r.ReadUInt16(), xlen = r.ReadUInt16(), clen = r.ReadUInt16();
        f.Position += 8;
        long local = r.ReadUInt32();
        string name = System.Text.Encoding.UTF8.GetString(r.ReadBytes(nlen));
        f.Position += xlen + clen;
        if (method == 0) list.Add((name, local, csize, 0));
    }
    foreach (var (name, local, size, _) in list) {
        f.Position = local + 26;
        int nlen = r.ReadUInt16(), xlen = r.ReadUInt16();
        yield return (name, local + 30 + nlen + xlen, size);
    }
}

// ---------------------------------------------------------------- Dev Kit: setup
string FindUE() {
    var cands = new List<string>();
    if (opts.TryGetValue("ue", out var u)) cands.Add(u);
    if (Environment.GetEnvironmentVariable("UE4_ROOT") is string env) cands.Add(env);
    try {
        var dat = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData),
            "Epic", "UnrealEngineLauncher", "LauncherInstalled.dat");
        if (File.Exists(dat))
            foreach (var e in JObject.Parse(File.ReadAllText(dat))["InstallationList"] ?? new JArray())
                if ((string?)e["AppName"] == "UE_4.17") cands.Add((string)e["InstallLocation"]!);
    } catch { }
    cands.Add(@"C:\Program Files\Epic Games\UE_4.17");
    foreach (var c in cands)
        if (File.Exists(Path.Combine(c, "Engine", "Binaries", "Win64", "UE4Editor-Cmd.exe"))) return c;
    throw new Exception("Unreal Engine 4.17 not found: install it from the Epic Games Launcher (or pass --ue <folder>)");
}

string Project() {
    string dir = Opt("project", Path.Combine(kit, "ShooterGame"));
    string up = Path.Combine(dir, "ShooterGame.uproject");
    if (!File.Exists(up)) throw new Exception("no ShooterGame.uproject in " + dir);
    return up;
}

// Runs UE4Editor-Cmd; prints the lines `show` picks; returns the exit code.
int RunEditor(string ue, string uproject, IEnumerable<string> extra, Func<string, bool> show) {
    var psi = new System.Diagnostics.ProcessStartInfo(Path.Combine(ue, "Engine", "Binaries", "Win64", "UE4Editor-Cmd.exe")) {
        RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false,
        StandardOutputEncoding = System.Text.Encoding.UTF8,
    };
    psi.ArgumentList.Add(uproject);
    foreach (var a in extra) psi.ArgumentList.Add(a);
    foreach (var a in new[] { "-unattended", "-nopause", "-NoSplash", "-nop4", "-stdout" }) psi.ArgumentList.Add(a);
    psi.Environment["OPENSSL_ia32cap"] = "~0x20000000";  // UE 4.17's OpenSSL crashes on CPUs with SHA extensions
    using var p = System.Diagnostics.Process.Start(psi)!;
    p.ErrorDataReceived += (_, e) => { };
    p.BeginErrorReadLine();
    string? line;
    while ((line = p.StandardOutput.ReadLine()) != null) {
        if (!show(line)) continue;
        int b = line.IndexOf("]Log");
        Console.WriteLine(b >= 0 && line.StartsWith("[") ? line[(line.IndexOf(']', b) + 1)..] : line);
    }
    p.WaitForExit();
    return p.ExitCode;
}

// UE 4.17 cooks to <project>\Saved\Cooked\Android_ASTC\ShooterGame\Content\<game path>: Windows' 260-character limit
void CheckPathLength(string projDir, int longestGamePath) {
    int len = Path.GetFullPath(projDir).Length + "/Saved/Cooked/Android_ASTC/ShooterGame/Content/".Length + longestGamePath + ".uasset".Length;
    if (len >= 260)
        throw new Exception($"the Dev Kit folder is too deep for Unreal Engine 4.17 ({len - 259} characters too long): " +
            @"move it to a short path such as C:\ArkDevKit");
}

int Setup() {
    string ue = FindUE(), uproject = Project();
    string game = Opt("game", Path.Combine(kit, "Game"));
    string work = Path.Combine(Path.GetDirectoryName(uproject)!, "Saved", "ArkDevKit");
    Console.WriteLine($"Unreal Engine 4.17: {ue}\ngame files: {game}\nproject: {uproject}");
    Console.WriteLine("1/2 reading the game's blueprints and icons...");
    OpenGame(game);
    Classes(new[] { "ShooterGame/Content/" }, work);
    var raw = JObject.Parse(File.ReadAllText(Path.Combine(work, "placeholders.json")));
    CheckPathLength(Path.GetDirectoryName(uproject)!, raw["classes"]!.Select(c => ((string)c["path"]!).Length - 6)
        .Concat(raw["textures"]!.Select(t => ((string)t["path"]!).Length - 6)).DefaultIfEmpty(0).Max());
    var manifest = new JObject { ["textures"] = raw["textures"], ["classes"] = Ordered((JArray)raw["classes"]!) };
    string mpath = Path.Combine(work, "manifest.json");
    File.WriteAllText(mpath, manifest.ToString(Formatting.None));
    Console.WriteLine("2/2 making the stand-ins in the project (a few minutes)...");
    var extra = new List<string> { "-run=ArkPlaceholders", "-manifest=" + mpath };
    if (opts.ContainsKey("force")) extra.Add("-force");
    // the editor's exit code counts every error it logged (even harmless ones): judge by the commandlet's own summary
    int failed = 0, summaries = 0;
    bool stillBad = false;
    int code = RunEditor(ue, uproject, extra, l => {
        var m = System.Text.RegularExpressions.Regex.Match(l, @"LogArkPlaceholders: Display: (textures|blueprints): .* (\d+) failed");
        if (m.Success) { summaries++; failed += int.Parse(m.Groups[2].Value); }
        if (l.Contains("still errors")) stillBad = true;
        return l.Contains("LogArkPlaceholders") && !l.Contains("saving again");
    });
    if (summaries < 2) { Console.WriteLine($"the editor stopped early (exit {code}): see ShooterGame/Saved/Logs/ShooterGame.log"); return 1; }
    if (failed > 0 || stillBad) { Console.WriteLine($"done with problems: {failed} stand-ins not made (details above)"); return 1; }
    Console.WriteLine("done: open the project with open_editor.bat");
    return 0;
}

// parents first; each class gets the defaults of its whole chain (children override, structs merge by field)
JArray Ordered(JArray classes) {
    var by = new Dictionary<string, JObject>();
    foreach (JObject c in classes) by[(string)c["path"]! + "." + (string)c["class"]!] = c;
    var done = new Dictionary<string, JObject>();
    var outList = new JArray();
    JObject Merge(JObject a, JObject b) {
        var r = (JObject)a.DeepClone();
        foreach (var p in b.Properties())
            r[p.Name] = p.Value is JObject po && r[p.Name] is JObject ro ? Merge(ro, po) : p.Value.DeepClone();
        return r;
    }
    JObject Visit(string key, HashSet<string> stack) {
        if (done.TryGetValue(key, out var d)) return d;
        var c = by[key];
        var props = (JObject)c["props"]!;
        string parent = (string)c["parent"]!;
        if (by.ContainsKey(parent) && stack.Add(key)) props = Merge(Visit(parent, stack), props);
        done[key] = props;
        var copy = (JObject)c.DeepClone();
        copy["props"] = props;
        copy.Remove("subobjects");
        copy.Remove("componentProps");
        outList.Add(copy);
        return props;
    }
    foreach (var k in by.Keys.OrderBy(k => k, StringComparer.Ordinal)) Visit(k, new HashSet<string>());
    return outList;
}

// ---------------------------------------------------------------- Dev Kit: build
int Build(string folder) {
    if (folder == "") throw new Exception("usage: arkdevkit build <folder in Content/Mods>");
    string ue = FindUE(), uproject = Project();
    string projDir = Path.GetDirectoryName(uproject)!;
    string src = Path.Combine(projDir, "Content", "Mods", folder);
    if (!Directory.Exists(src)) throw new Exception($"no folder Content/Mods/{folder} in the project");
    // the mod's own files (mod.json, main.as...) live in ModSources\<folder>
    string sources = Opt("sources", Path.Combine(kit, "ModSources", folder));
    var mod = new JObject();
    string srcManifest = Path.Combine(sources, "mod.json");
    if (File.Exists(srcManifest)) mod = JObject.Parse(File.ReadAllText(srcManifest));
    string id = (string?)mod["id"] ?? new string(folder.ToLowerInvariant().Select(ch => char.IsLetterOrDigit(ch) ? ch : '_').ToArray());
    string outDir = Opt("out", Path.Combine(kit, "Mods", id));
    if (!opts.ContainsKey("no-cook")) {
        Console.WriteLine($"cooking Content/Mods/{folder} for Android (first time: several minutes)...");
        string content = Path.Combine(projDir, "Content");
        CheckPathLength(projDir, Directory.GetFiles(content, "*.uasset", SearchOption.AllDirectories)
            .Select(f => Path.GetRelativePath(content, f).Length - ".uasset".Length).DefaultIfEmpty(0).Max());
        var started = DateTime.Now;
        int code = RunEditor(ue, uproject, new[] { "-run=Cook", "-targetplatform=Android_ASTC", "-unversioned", "-iterate",
            "-cookdir=" + src }, l => l.Contains("Error:"));
        if (code != 0) {
            // errors in other packages (game stand-ins it uses) do not matter if every asset of the mod is cooked
            string cookedMod = Path.Combine(projDir, "Saved", "Cooked", "Android_ASTC", "ShooterGame", "Content", "Mods", folder);
            var missing = Directory.GetFiles(src, "*.u*", SearchOption.AllDirectories)
                .Where(f => f.EndsWith(".uasset") || f.EndsWith(".umap"))
                .Where(f => {
                    var c = Path.Combine(cookedMod, Path.GetRelativePath(src, f));
                    return !File.Exists(c) || File.GetLastWriteTime(c) < File.GetLastWriteTime(f);
                }).ToList();
            if (missing.Count > 0) throw new Exception($"cook failed (exit {code}): not cooked: " + string.Join(", ", missing.Select(Path.GetFileName)));
            Console.WriteLine($"the cook reported errors outside Content/Mods/{folder} (shown above); the mod itself is cooked");
        }
    }
    string cooked = Path.Combine(projDir, "Saved", "Cooked", "Android_ASTC", "ShooterGame", "Content", "Mods", folder);
    if (!Directory.Exists(cooked)) throw new Exception($"nothing cooked in {cooked}: are the assets saved in the editor?");
    var files = Directory.GetFiles(cooked, "*", SearchOption.AllDirectories).OrderBy(f => f, StringComparer.Ordinal)
        .Select(f => ("Mods/" + folder + "/" + Path.GetRelativePath(cooked, f).Replace('\\', '/'), f)).ToList();
    Directory.CreateDirectory(Path.Combine(outDir, "paks"));
    if (Directory.Exists(sources))
        foreach (var f in Directory.GetFiles(sources, "*", SearchOption.AllDirectories)) {
            string to = Path.Combine(outDir, Path.GetRelativePath(sources, f));
            Directory.CreateDirectory(Path.GetDirectoryName(to)!);
            File.Copy(f, to, true);
        }
    string pak = Path.Combine(outDir, "paks", id + ".pak");
    WritePak(pak, files, "../../../ShooterGame/Content/");
    mod["id"] ??= id;
    mod["name"] ??= folder;
    mod["version"] ??= "0.1.0";
    mod["description"] ??= "Made in the ARK Mobile Dev Kit.";
    mod["authors"] ??= new JArray();
    mod["loader"] ??= ">=1.0";
    mod["paks"] = new JArray("paks/" + id + ".pak");
    File.WriteAllText(Path.Combine(outDir, "mod.json"), mod.ToString(Formatting.Indented));
    Console.WriteLine($"{files.Count} files -> {pak}\nmod folder: {outDir} (copy it to ArkMods on the device)");
    return 0;
}

// UE 4.17 pak, version 4: zlib in 64 KB blocks, no encryption (as tools/pak.py create)
void WritePak(string path, List<(string name, string file)> files, string mount) {
    const int Block = 64 * 1024;
    using var outF = new FileStream(path, FileMode.Create);
    using var w = new BinaryWriter(outF);
    var index = new MemoryStream();
    var iw = new BinaryWriter(index);
    void FString(BinaryWriter bw, string s) {
        if (s.All(ch => ch < 128)) { bw.Write(s.Length + 1); bw.Write(System.Text.Encoding.ASCII.GetBytes(s)); bw.Write((byte)0); }
        else { bw.Write(-(s.Length + 1)); bw.Write(System.Text.Encoding.Unicode.GetBytes(s)); bw.Write((short)0); }
    }
    byte[] Entry(long offset, long size, long usize, List<(long, long)> blocks, byte[] sha, int blockSize) {
        var m = new MemoryStream();
        var bw = new BinaryWriter(m);
        bw.Write(offset); bw.Write(size); bw.Write(usize); bw.Write(blocks.Count > 0 ? 1 : 0); bw.Write(sha);
        if (blocks.Count > 0) { bw.Write(blocks.Count); foreach (var (a, b) in blocks) { bw.Write(a); bw.Write(b); } }
        bw.Write((byte)0); bw.Write(blockSize);
        return m.ToArray();
    }
    FString(iw, mount);
    iw.Write(files.Count);
    foreach (var (name, file) in files) {
        byte[] data = File.ReadAllBytes(file);
        var chunks = new List<byte[]>();
        for (int i = 0; i < data.Length; i += Block) {
            var m = new MemoryStream();
            using (var z = new ZLibStream(m, CompressionLevel.SmallestSize, true)) z.Write(data, i, Math.Min(Block, data.Length - i));
            chunks.Add(m.ToArray());
        }
        byte[] payload = chunks.SelectMany(c => c).ToArray();
        byte[] sha = SHA1.HashData(payload);
        long start = outF.Position;
        int hdrLen = Entry(0, 0, 0, chunks.Select(_ => (0L, 0L)).ToList(), sha, 0).Length;
        var blocks = new List<(long, long)>();
        long posB = start + hdrLen;
        foreach (var c in chunks) { blocks.Add((posB, posB + c.Length)); posB += c.Length; }
        int bs = data.Length == 0 ? 0 : Math.Min(Block, data.Length);
        w.Write(Entry(0, payload.Length, data.Length, blocks, sha, bs));  // the copy in front of the data has Offset 0
        w.Write(payload);
        FString(iw, name);
        iw.Write(Entry(start, payload.Length, data.Length, blocks, sha, bs));
    }
    byte[] idx = index.ToArray();
    long ioff = outF.Position;
    w.Write(idx);
    w.Write((byte)0); w.Write(0x5A6F12E1u); w.Write(4); w.Write(ioff); w.Write((long)idx.Length); w.Write(SHA1.HashData(idx));
}

string Norm(string p) => p.Replace('\\', '/').TrimStart('/');

IEnumerable<string> Packages(string prefix) {
    prefix = Norm(prefix);
    return provider.Files.Keys
        .Where(k => k.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) && k.EndsWith(".uasset", StringComparison.OrdinalIgnoreCase))
        .Distinct(StringComparer.OrdinalIgnoreCase).OrderBy(k => k);
}

int Export(string prefix, string outDir) {
    if (Norm(prefix).Count(c => c == '/') < 3) { Console.Error.WriteLine("refusing a short prefix (exports too much): " + prefix); return 1; }
    if (!Packages(prefix).Any()) { Console.Error.WriteLine("nothing under " + prefix); return 1; }
    var opt = new ExportOptions(meshFormat: EMeshFormat.Gltf2, textureFormat: ETextureFormat.Png,
        texturePlatform: ETexturePlatform.DesktopMobile, exportMaterials: false);
    var session = new ExportSession(null!);
    int queued = 0, json = 0, failed = 0;
    foreach (var pkgPath in Packages(prefix)) {
        try {
            var exports = provider.LoadPackage(pkgPath).GetExports().ToList();
            bool media = false;
            foreach (var e in exports)
                if (e is UTexture2D || e is UStaticMesh || e is USkeletalMesh) { session.Add(e); media = true; queued++; }
            if (!media) {
                string rel = pkgPath[..^".uasset".Length];
                if (rel.StartsWith("ShooterGame/Content/", StringComparison.OrdinalIgnoreCase)) rel = rel["ShooterGame/Content/".Length..];
                string file = Path.Combine(outDir, rel.Replace('/', Path.DirectorySeparatorChar)) + ".json";
                Directory.CreateDirectory(Path.GetDirectoryName(file)!);
                File.WriteAllText(file, JsonConvert.SerializeObject(exports, Formatting.Indented));
                json++;
            }
        } catch (Exception ex) {
            failed++;
            Console.Error.WriteLine($"{pkgPath}: {ex.Message}");
        }
    }
    var result = session.RunAsync(outDir, opt, null!, CancellationToken.None).GetAwaiter().GetResult();
    Console.Error.WriteLine($"media {queued} ({result}), json {json}, failed {failed}");
    return 0;
}

// "ShooterGame/Content/A/B.0" + "Texture2D'B'" -> "/Game/A/B.B"; "/Script/ShooterGame" + "Class'X'" -> "/Script/ShooterGame.X"
string? GamePath(string objectPath, string objectName) {
    int q = objectName.IndexOf('\''), dot = objectPath.LastIndexOf('.');
    string name = q >= 0 ? objectName[(q + 1)..^1] : objectName;
    string pkg = dot > objectPath.LastIndexOf('/') ? objectPath[..dot] : objectPath;
    if (pkg.StartsWith("/Script/")) return pkg + "." + name;
    if (pkg.StartsWith("ShooterGame/Content/", StringComparison.OrdinalIgnoreCase)) pkg = "/Game/" + pkg["ShooterGame/Content/".Length..];
    else if (pkg.StartsWith("Engine/Content/", StringComparison.OrdinalIgnoreCase)) pkg = "/Engine/" + pkg["Engine/Content/".Length..];
    else return null;
    return pkg + "." + name;
}

string ClassOf(string objectName) { int q = objectName.IndexOf('\''); return q >= 0 ? objectName[..q] : ""; }

// CUE4Parse JSON -> plain values: object refs -> path strings, texts -> their string, everything else as is.
// null = leave the property out (references to the class's own components: the editor makes its own).
JToken? Plain(JToken t, HashSet<string> textures) {
    if (t is JObject o) {
        if (o["ObjectPath"] is JValue op && o["ObjectName"] is JValue on) {
            var path = GamePath((string)op!, (string)on!);
            if (path != null && (path.Contains(':') || path.Contains(".Default__"))) return null;
            if (path != null && ClassOf((string)on!) == "Texture2D") textures.Add(path);
            return path == null ? JValue.CreateNull() : new JValue(path);
        }
        if (o["AssetPathName"] is JValue ap) {  // StringAssetReference (soft reference)
            string a = (string?)ap ?? "";
            return new JValue(a == "None" ? "" : a);
        }
        if (o["SourceString"] != null || o["CultureInvariantString"] != null)
            return new JValue((string?)o["SourceString"] ?? (string?)o["CultureInvariantString"] ?? "");
        var r = new JObject();
        foreach (var p in o.Properties()) {
            if (p.Name == "Hex") continue;  // FColor / FLinearColor extra
            var v = Plain(p.Value, textures);
            if (v != null) r[p.Name] = v;
        }
        return r;
    }
    if (t is JArray a2) return new JArray(a2.Select(x => Plain(x, textures) ?? JValue.CreateNull()));
    return t;
}

int Classes(string[] prefixes, string outDir) {
    var queue = new Queue<string>();
    var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
    foreach (var pre in prefixes)
        foreach (var p in Packages(pre)) if (seen.Add(p)) queue.Enqueue(p);
    var classes = new JArray();
    var textures = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
    int scanned = 0, failed = 0;
    var watch = System.Diagnostics.Stopwatch.StartNew();
    while (queue.Count > 0) {
        var pkgPath = queue.Dequeue();
        if (++scanned % 500 == 0) Console.Error.WriteLine($"  {scanned} packages, {classes.Count} classes, {watch.Elapsed:mm\\:ss}");
        try {
            var pkg = provider.LoadPackage(pkgPath);
            if (pkg is Package legacy && !legacy.ExportMap.Any(e => e.ClassName == "BlueprintGeneratedClass")) continue;
            var exports = JArray.Parse(JsonConvert.SerializeObject(pkg.GetExports()));
            var cls = exports.FirstOrDefault(e => (string?)e["Type"] == "BlueprintGeneratedClass");
            if (cls == null) continue;
            string name = (string)cls["Name"]!;
            var super = cls["Super"] ?? cls["SuperStruct"];
            string? parent = super is JObject so ? GamePath((string)so["ObjectPath"]!, (string)so["ObjectName"]!) : null;
            if (parent == null) continue;
            if (parent.StartsWith("/Game/")) {
                string parentPkg = "ShooterGame/Content/" + parent[6..parent.LastIndexOf('.')] + ".uasset";
                if (seen.Add(parentPkg)) queue.Enqueue(parentPkg);
            }
            var cdo = exports.FirstOrDefault(e => ((string?)e["Name"] ?? "").StartsWith("Default__"));
            string gamePath = "/Game/" + pkgPath["ShooterGame/Content/".Length..^".uasset".Length];
            // default subobjects of the class defaults (components made in C++): name -> {class, attach};
            // and the properties that point at them (MyStaticMesh -> StructureMesh, RootComponent -> SceneRoot)
            var subs = new JObject();
            var compProps = new JObject();
            string cdoName = (string?)cdo?["Name"] ?? "";
            string SubName(JToken? r) {
                var on = r is JObject ro ? (string?)ro["ObjectName"] : null;
                if (on == null || !on.Contains(cdoName + ":")) return "";
                return on[(on.LastIndexOf(':') + 1)..].TrimEnd('\'');
            }
            foreach (var e in exports)
                if (cdoName != "" && e["Outer"] is JObject outer && ((string?)outer["ObjectName"] ?? "").EndsWith("'" + cdoName + "'")) {
                    string attach = SubName(e["Properties"]?["AttachParent"]);
                    subs[(string)e["Name"]!] = new JObject { ["class"] = (string?)e["Type"], ["attach"] = attach == "" ? null : attach };
                }
            if (cdo?["Properties"] is JObject cp)
                foreach (var p in cp.Properties()) {
                    string sn = SubName(p.Value);
                    if (sn != "" && subs[sn] != null) compProps[p.Name] = sn;
                }
            classes.Add(new JObject {
                ["path"] = gamePath,
                ["class"] = name,
                ["parent"] = parent,
                ["subobjects"] = subs,
                ["componentProps"] = compProps,
                ["props"] = cdo?["Properties"] is JObject props ? Plain(props, textures) ?? new JObject() : new JObject(),
            });
        } catch (Exception ex) {
            failed++;
            Console.Error.WriteLine($"{pkgPath}: {ex.Message}");
        }
    }
    Console.Error.WriteLine($"{scanned} packages, {classes.Count} classes, {textures.Count} textures, failed {failed}, {watch.Elapsed:mm\\:ss}");

    var texDir = Path.Combine(outDir, "textures");
    var texList = new JArray();
    var opt = new ExportOptions(textureFormat: ETextureFormat.Png, texturePlatform: ETexturePlatform.DesktopMobile);
    foreach (var t in textures.OrderBy(x => x)) {
        string pkgName = t[..t.LastIndexOf('.')];
        if (!pkgName.StartsWith("/Game/")) continue;  // engine content: the editor has its own
        string png = Path.Combine(texDir, pkgName[6..].Replace('/', Path.DirectorySeparatorChar)) + ".png";
        try {
            if (!File.Exists(png)) {
                var tex = provider.LoadPackage("ShooterGame/Content/" + pkgName[6..] + ".uasset").GetExports().OfType<UTexture2D>().First();
                var bmp = CUE4Parse_Conversion.Textures.TextureDecoder.Decode(tex, opt, CancellationToken.None);
                if (bmp == null) throw new Exception("not decoded");
                Directory.CreateDirectory(Path.GetDirectoryName(png)!);
                File.WriteAllBytes(png, CUE4Parse_Conversion.Textures.TextureEncoder.Encode(bmp, opt, out _, CancellationToken.None));
            }
            texList.Add(new JObject { ["path"] = pkgName, ["png"] = Path.GetFullPath(png) });
        } catch (Exception ex) {
            Console.Error.WriteLine($"{t}: {ex.Message}");
        }
    }
    Directory.CreateDirectory(outDir);
    File.WriteAllText(Path.Combine(outDir, "placeholders.json"),
        new JObject { ["classes"] = classes, ["textures"] = texList }.ToString(Formatting.Indented));
    Console.Error.WriteLine($"textures written {texList.Count}; {Path.Combine(outDir, "placeholders.json")}");
    return 0;
}

// A window [offset, offset+length) of a stream: a pak stored inside an .obb.
class SubStream : Stream {
    readonly Stream _s; readonly long _off, _len; long _pos;
    public SubStream(Stream s, long off, long len) { _s = s; _off = off; _len = len; }
    public override bool CanRead => true;
    public override bool CanSeek => true;
    public override bool CanWrite => false;
    public override long Length => _len;
    public override long Position { get => _pos; set => _pos = value; }
    public override int Read(byte[] buffer, int offset, int count) {
        if (_pos >= _len) return 0;
        count = (int)Math.Min(count, _len - _pos);
        lock (_s) {
            _s.Position = _off + _pos;
            int n = _s.Read(buffer, offset, count);
            _pos += n;
            return n;
        }
    }
    public override long Seek(long offset, SeekOrigin origin) =>
        _pos = origin switch { SeekOrigin.Begin => offset, SeekOrigin.Current => _pos + offset, _ => _len + offset };
    public override void Flush() { }
    public override void SetLength(long value) => throw new NotSupportedException();
    public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();
}
