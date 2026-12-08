// Netplay: host the current island as a listen server, or join a friend's by IP.
//
// The mobile game has the engine's networking but was never meant to host players; what the
// host needs is fixed here:
//   - the game session reserves 10 Primal Pass slots out of 8, so every player gets
//     "Free Slots Full." -> the reservation is set to 0 while hosting;
//   - HUD code runs for every player controller on the server and remote players have no HUD
//     (null dereference in AShooterHUD::CanShowMultiUseUIFor) -> a native hook returns false;
//   - players are never given their saved survivor back: the mobile build's
//     AShooterGameMode::HandleStartingNewPlayer is empty, so nobody's profile (<id>.arkprofile)
//     is loaded on login and everyone gets "spawn new survivor", which then overwrites the
//     profile -> when a player has no pawn and no player data, the server calls the game's own
//     StartNewShooterPlayer (loads the profile, puts the player back into their sleeping body,
//     or offers RESPAWN with their level and engrams);
//   - the server streams in only the part of the map around the host (UWorldComposition::
//     UpdateStreamingState gets the local player's location only), so a far player would have no
//     ground under them; that is why the game pulls remote players back to the host
//     (AShooterGameMode::ListenServerClampPlayerLocations: farther than
//     30590 * GListenServerTetherDistanceMultiplier, or in none of the host's streaming tiles)
//     -> the locations of all players are passed to the streaming, the tile test of the pull-back
//     is skipped (only the distance is left), and the distance is a setting (0 = off).
// The SERVER window edits game settings on the host (empty in config.ini = game default).
//
// The server address is the `server` setting of config.ini (netplay_join.bat on the PC writes it).
#pragma native "UPrimalPlayerData@ AShooterGameMode::GetPlayerDataFor(AShooterPlayerController@, bool &out, bool, const FPrimalPlayerCharacterConfigStruct &in, bool, bool)" "_ZN16AShooterGameMode16GetPlayerDataForEP24AShooterPlayerControllerRbbRK34FPrimalPlayerCharacterConfigStructbb"
#pragma native "uint64 FMemory_Malloc(uint64, uint)" "_ZN7FMemory6MallocEyj"
#pragma native "void FMemory_Free(uint64)" "_ZN7FMemory4FreeEPv"
#pragma native "void AShooterGameMode::SaveWorld(bool, bool)" "_ZN16AShooterGameMode9SaveWorldEbb"
#pragma native "void FViewport_SetGameRenderingEnabled(bool, int)" "_ZN9FViewport23SetGameRenderingEnabledEbi"
#pragma native "void AShooterGameMode::StartNewShooterPlayer(APlayerController@, bool, bool, const FPrimalPlayerCharacterConfigStruct &in)" "_ZN16AShooterGameMode21StartNewShooterPlayerEP17APlayerControllerbbRK34FPrimalPlayerCharacterConfigStruct"


UI::Window win("Netplay");
UI::Window serverWin(ark::Tr("Server settings"));
UI::Control status;
UI::Control serverLabel;
string map = ark::Config("map", "M_TheIsland");
int maxPlayers = ark::Config("max_players", 10);

string Server() { return ark::Config("server", ""); }

void ShowServer() {
    string s = Server();
    serverLabel.Text = ark::Tr("Server: ") + (s == "" ? ark::Tr("not set (netplay_join.bat or config.ini)") : s);
}

void Host() {
    status.Text = ark::Tr("Starting the server...");
    print("netplay: hosting " + map);
    ark::ExecCommand("open " + map + "?listen");
}

void Join() {
    string s = Server();
    if (s == "") { status.Text = ark::Tr("Set the server address first."); return; }
    status.Text = ark::Tr("Connecting to ") + s + "...";
    print("netplay: joining " + s);
    ark::ExecCommand("open " + s);
}

void Leave() {
    ark::ExecCommand("disconnect");
}

// ---------------------------------------------------------------- host state

UWorld@ World() { return cast<UWorld>(ark::GetWorld()); }

// The game mode of a listen server we host (null in single player, on a client, in the menu).
AShooterGameMode@ HostedMode() {
    APlayerController@ pc = cast<APlayerController>(ark::GetPlayerController());
    if (pc is null || !UKismetSystemLibrary::IsServer(pc) || UKismetSystemLibrary::IsStandalone(pc)) return null;
    UWorld@ w = World();
    return w is null ? null : cast<AShooterGameMode>(w.AuthorityGameMode);
}

AShooterGameState@ GameStateOf(AShooterGameMode@ gm) {
    UWorld@ w = World();
    return w is null ? null : cast<AShooterGameState>(w.GameState);
}

// Server side: free slots for everyone (the game session is recreated with each map).
void FixSlots(AShooterGameMode@ gm) {
    AShooterGameSession@ gs = cast<AShooterGameSession>(gm.GameSession);
    if (gs is null || (gs.NumReservedSlotsConfig == 0 && gs.MaxPlayers >= maxPlayers)) return;
    gs.NumReservedSlotsConfig = 0;
    if (gs.MaxPlayers < maxPlayers) gs.MaxPlayers = maxPlayers;
    print("netplay: hosting, " + gs.MaxPlayers + " player slots");
    status.Text = ark::Tr("Hosting. Friends join with your IP.");
}

// ---------------------------------------------------------------- survivors

// Called on the server when a player's client has loaded the map and has no pawn yet. The
// mobile game skips the login step that gives a returning player their survivor back; this is
// that step: the player's profile is looked up (in memory, then <id>.arkprofile) and, if there
// is one, StartNewShooterPlayer possesses the player's sleeping body or shows the respawn
// screen for that survivor. Returns true if the player was handled.
bool RestoreSurvivor(AShooterPlayerController@ pc) {
    if (pc is null || pc.Pawn !is null) return false;
    AShooterPlayerState@ ps = cast<AShooterPlayerState>(pc.PlayerState);
    if (ps is null || ps.MyPlayerData !is null) return false;  // already has a survivor: the game knows
    UWorld@ w = World();
    AShooterGameMode@ gm = w is null ? null : cast<AShooterGameMode>(w.AuthorityGameMode);
    if (gm is null || UKismetSystemLibrary::IsStandalone(gm)) return false;
    FPrimalPlayerCharacterConfigStruct config;
    bool created = false;
    UPrimalPlayerData@ data = gm.GetPlayerDataFor(pc, created, false, config, false, true);  // find or load, never create
    if (data is null) {
        print("netplay: " + ps.PlayerName + ": no saved survivor, new player");
        return false;
    }
    gm.StartNewShooterPlayer(pc, false, true, config);
    print("netplay: " + ps.PlayerName + ": saved survivor restored" + (pc.Pawn !is null ? " (back in their body)" : " (respawn screen)"));
    return pc.Pawn !is null;
}

// ---------------------------------------------------------------- server settings

// One game setting on the host. `where`: 0 = ShooterGameMode, 1 = ShooterGameState, 2 = both.
// kind: 0 float, 1 int, 2 bool. Empty value in config.ini = leave the game's own value.
class Setting {
    string key, label, field;
    int where, kind;
    float min, max, step;
    UI::Control ctl;
    bool isSet;
    float value;
    bool haveOriginal;
    float original;  // the game's value, put back on reset / unload
    Setting(const string &in key, const string &in en, int where, const string &in field,
            int kind, float min = 0, float max = 10, float step = 0.25f) {
        this.key = key; this.label = en;  // shown translated: window texts by arkml.ui, messages via ark::Tr this.where = where; this.field = field;
        this.kind = kind; this.min = min; this.max = max; this.step = step;
    }
    void Changed(float v) { isSet = true; value = v; ark::SaveConfig(key, Text(v)); }
    void ChangedBool(bool on) { Changed(on ? 1 : 0); }
    string Text(float v) {
        if (kind == 2) return v != 0 ? "true" : "false";
        if (kind == 1) return "" + int(v);
        return formatFloat(v, "", 0, 2);
    }
}

const int GM = 0, GS = 1, BOTH = 2;
const int F = 0, I = 1, B = 2;
array<Setting@> SETTINGS = {
    Setting("third_person", "Third person view", GS, "bAllowThirdPersonPlayer", B),
    Setting("map_player_location", "Players on the map", GS, "bMapPlayerLocation", B),
    Setting("crosshair", "Crosshair", GS, "bServerCrosshair", B),
    Setting("pve_no_friendly_fire", "No friendly fire", BOTH, "bPvEDisableFriendlyFire", B),
    Setting("max_tribe_players", "Max players in a tribe", BOTH, "MaxNumberOfPlayersInTribe", I, 1, 50, 1),
    Setting("day_cycle_speed", "Day cycle speed", GS, "DayCycleSpeedScale", F, 0.1f, 10, 0.1f),
    Setting("day_speed", "Day length speed", GS, "DayTimeSpeedScale", F, 0.1f, 10, 0.1f),
    Setting("night_speed", "Night length speed", GS, "NightTimeSpeedScale", F, 0.1f, 10, 0.1f),
    Setting("dino_damage", "Wild dino damage", GM, "DinoDamageMultiplier", F),
    Setting("dino_resistance", "Wild dino resistance", GM, "DinoResistanceMultiplier", F),
    Setting("tamed_dino_resistance", "Tamed dino resistance", GM, "TamedDinoResistanceMultiplier", F),
    Setting("structure_damage", "Structure damage", GM, "StructureDamageMultiplier", F),
    Setting("structure_resistance", "Structure resistance", GM, "StructureResistanceMultiplier", F),
    Setting("dino_food_drain", "Dino food drain", GM, "DinoCharacterFoodDrainMultiplier", F),
    Setting("dino_stamina_drain", "Dino stamina drain", GM, "DinoCharacterStaminaDrainMultiplier", F),
    Setting("dino_health_recovery", "Dino health recovery", GM, "DinoCharacterHealthRecoveryMultiplier", F),
    Setting("resource_health", "Resource node health", GM, "HarvestHealthMultiplier", F),
    Setting("spoiling_time", "Spoiling time", BOTH, "GlobalSpoilingTimeMultiplier", F),
    Setting("item_decomposition", "Dropped item lifetime", BOTH, "GlobalItemDecompositionTimeMultiplier", F),
    Setting("corpse_decomposition", "Corpse lifetime", BOTH, "GlobalCorpseDecompositionTimeMultiplier", F),
    Setting("crop_growth", "Crop growth speed", GM, "CropGrowthSpeedMultiplier", F),
    Setting("crop_decay", "Crop decay speed", GM, "CropDecaySpeedMultiplier", F),
    Setting("mating_interval", "Mating interval", GM, "MatingIntervalMultiplier", F),
    Setting("egg_hatch_speed", "Egg hatch speed", BOTH, "EggHatchSpeedMultiplier", F, 0, 50, 0.5f),
    Setting("baby_mature_speed", "Baby mature speed", GM, "BabyMatureSpeedMultiplier", F, 0, 50, 0.5f),
    Setting("baby_food", "Baby food consumption", GM, "BabyFoodConsumptionSpeedMultiplier", F),
    Setting("imprinting_speed", "Imprinting speed", GM, "BabyImprintingSpeedScale", F),
    Setting("cuddle_interval", "Cuddle interval", GM, "BabyCuddleIntervalMultiplier", F),
    Setting("anyone_imprint", "Anyone can imprint", GS, "bAllowAnyoneBabyImprintCuddle", B),
    Setting("egg_lay_interval", "Egg laying interval", GM, "LayEggIntervalMultiplier", F)
};

// Leash: how far remote players may go from the host (game default 30590 units = ~306 m).
const float LEASH_BASE = 30590;
const float LEASH_DEFAULT_M = LEASH_BASE / 100;
uint64 leashAddr = 0;
float leashOriginal = 1;
bool leashSet = false, leashOff = false;
float leashMeters = LEASH_DEFAULT_M;
UI::Control leashCtl;

void LeashChanged(float m) {
    leashSet = true;
    leashMeters = m;
    leashOff = m <= 0;
    ark::SaveConfig("leash_distance_m", formatFloat(m, "", 0, 0));
    ApplyLeash();
}

// The game state's ListenServerTetherDistanceMultiplier is copied into the global the clamp reads.
void ApplyLeash() {
    float mult = !leashSet || leashOff ? leashOriginal : leashMeters * 100 / LEASH_BASE;
    UWorld@ w = World();
    AShooterGameState@ gs = w is null ? null : cast<AShooterGameState>(w.GameState);
    if (gs !is null && gs.ListenServerTetherDistanceMultiplier != mult) gs.ListenServerTetherDistanceMultiplier = mult;
    if (leashAddr != 0 && mem::ReadFloat(leashAddr) != mult) mem::WriteFloat(leashAddr, mult);
}

// ---------------------------------------------------------------- map around every player

const int MAX_POINTS = 16;
uint64 points = 0;  // FVector[MAX_POINTS], the locations the server streams the map around
bool streamAll = true;
bool inClamp = false;
int lastPoints = 0;

// Appends the location of every remote player's pawn after the first `at` points.
int AddRemotePlayers(int at) {
    UWorld@ w = World();
    AGameStateBase@ gs = w is null ? null : w.GameState;
    if (gs is null) return at;
    for (uint i = 0; i < gs.PlayerArray.Num() && at < MAX_POINTS; i++) {
        APlayerState@ ps = gs.PlayerArray[i];
        APlayerController@ pc = ps is null ? null : cast<APlayerController>(ps.GetOwner());
        if (pc is null || pc.IsLocalController() || pc.Pawn is null) continue;
        FVector v = pc.Pawn.K2_GetActorLocation();
        uint64 a = points + uint64(at) * 12;
        mem::WriteFloat(a, v.X); mem::WriteFloat(a + 4, v.Y); mem::WriteFloat(a + 8, v.Z);
        at++;
    }
    return at;
}

// UWorldComposition::UpdateStreamingState(const FVector* Locations, int32 Num), every frame.
void StreamingHook(ark::NativeCall@ c) {
    if (!streamAll || points == 0 || HostedMode() is null) return;
    uint64 src = c.Arg(1);
    int n = int(c.Arg(2) & 0xffffffff);
    if (src == 0 || n < 1 || n > 8) return;
    for (int i = 0; i < n * 3; i++) mem::WriteFloat(points + uint64(i) * 4, mem::ReadFloat(src + uint64(i) * 4));
    int total = AddRemotePlayers(n);
    if (total != lastPoints) { lastPoints = total; print("netplay: map streamed around " + total + " location(s)"); }
    if (total == n) return;
    c.SetArg(1, points);
    c.SetArg(2, uint64(total));
}

uint64 Addr(UObject@ o, Setting@ s) { return o is null ? 0 : ark::FieldAddress(o, s.field); }

float Read(uint64 a, int kind) {
    if (kind == B) return (mem::ReadU8(a) & 1) != 0 ? 1 : 0;
    if (kind == I) return float(mem::ReadI32(a));
    return mem::ReadFloat(a);
}

void Write(uint64 a, int kind, float v) {
    if (a == 0 || Read(a, kind) == v) return;
    if (kind == B) mem::WriteU8(a, (mem::ReadU8(a) & 0xFE) | (v != 0 ? 1 : 0));
    else if (kind == I) mem::WriteI32(a, int(v));
    else mem::WriteFloat(a, v);
}

AShooterGameMode@ appliedMode;  // the map the originals belong to

void ApplySettings(AShooterGameMode@ gm) {
    AShooterGameState@ gs = GameStateOf(gm);
    if (appliedMode is null || !appliedMode.IsValid() || appliedMode !is gm) {  // a new map: its own defaults
        @appliedMode = gm;
        for (uint i = 0; i < SETTINGS.length(); i++) {
            Setting@ s = SETTINGS[i];
            uint64 a = Addr(s.where == GS ? cast<UObject>(gs) : cast<UObject>(gm), s);
            s.haveOriginal = a != 0;
            if (a != 0) s.original = Read(a, s.kind);
            if (!s.isSet && a != 0) {  // show the game's value
                if (s.kind == B) s.ctl.On = s.original != 0;
                else s.ctl.Value = s.original;
            }
        }
    }
    for (uint i = 0; i < SETTINGS.length(); i++) {
        Setting@ s = SETTINGS[i];
        if (!s.isSet) continue;
        if (s.where != GS) Write(Addr(gm, s), s.kind, s.value);
        if (s.where != GM) Write(Addr(gs, s), s.kind, s.value);
    }
}

void RestoreSettings() {
    if (appliedMode is null || !appliedMode.IsValid()) return;
    AShooterGameState@ gs = GameStateOf(appliedMode);
    for (uint i = 0; i < SETTINGS.length(); i++) {
        Setting@ s = SETTINGS[i];
        if (!s.haveOriginal) continue;
        if (s.where != GS) Write(Addr(appliedMode, s), s.kind, s.original);
        if (s.where != GM) Write(Addr(gs, s), s.kind, s.original);
    }
}

void ResetAll() {
    RestoreSettings();
    for (uint i = 0; i < SETTINGS.length(); i++) {
        Setting@ s = SETTINGS[i];
        s.isSet = false;
        ark::SaveConfig(s.key, "");
        if (!s.haveOriginal) continue;
        if (s.kind == B) s.ctl.On = s.original != 0;
        else s.ctl.Value = s.original;
    }
    leashSet = false; leashOff = false; leashMeters = LEASH_DEFAULT_M;
    leashCtl.Value = LEASH_DEFAULT_M;
    ark::SaveConfig("leash_distance_m", "");
    ApplyLeash();
    print("netplay: server settings reset to the game's");
}

void BuildServerWindow() {
    serverWin.Label(ark::Tr("Work while you host."));
    serverWin.Label(ark::Tr("XP, taming, harvest: Rates mod."));
    string lm = ark::Config("leash_distance_m", "");
    if (lm != "") { leashSet = true; leashMeters = parseFloat(lm); leashOff = leashMeters <= 0; }
    leashCtl = serverWin.Number(ark::Tr("Leash to host, m (0=off)"), 0, 10000, 50,
                                leashSet ? leashMeters : LEASH_DEFAULT_M, UI::NumberFn(LeashChanged));
    serverWin.Check(ark::Tr("Map around all players"), streamAll,
                    function(bool on) { streamAll = on; ark::SaveConfig("stream_around_players", on); });
    for (uint i = 0; i < SETTINGS.length(); i++) {
        Setting@ s = SETTINGS[i];
        string v = ark::Config(s.key, "");
        s.isSet = v != "";
        if (s.isSet) s.value = s.kind == B ? ((v == "true" || v == "1" || v == "on") ? 1 : 0) : parseFloat(v);
        if (s.kind == B) s.ctl = serverWin.Check(s.label, s.isSet && s.value != 0, UI::CheckFn(s.ChangedBool));
        else s.ctl = serverWin.Number(s.label, s.min, s.max, s.step, s.isSet ? s.value : 1, UI::NumberFn(s.Changed));
    }
    serverWin.Button(ark::Tr("RESET ALL TO GAME VALUES"), function() { ResetAll(); });
}

// ---------------------------------------------------------------- dedicated server

// `dedicated = true` in config.ini: the game is only a server. It hosts the island by itself as
// soon as the main menu is up, never spawns a survivor of its own, draws no world (the 3D scene is
// switched off, the menus still work) and saves the island every `save_minutes`.
bool dedicated = false;
bool renderingOff = false;
float hostAskedAt = -1000;
float lastSave = 0;
float saveMinutes = 10;
string playerList = "";

bool InMainMenu() {
    UWorld@ w = World();
    if (w is null) return false;
    string level = UGameplayStatics::GetCurrentLevelName(w, true);
    return level.findFirst("MainMenu") >= 0;
}

void SetRendering(bool on) {
    if (renderingOff == !on) return;
    renderingOff = !on;
    FViewport_SetGameRenderingEnabled(on, 0);
    print("netplay: world rendering " + (on ? "on" : "off"));
}

// Names of the remote players, "a, b" (the host itself is not a player in dedicated mode).
string RemotePlayers(int &out n) {
    n = 0;
    string names = "";
    UWorld@ w = World();
    AGameStateBase@ gs = w is null ? null : w.GameState;
    if (gs is null) return names;
    for (uint i = 0; i < gs.PlayerArray.Num(); i++) {
        APlayerState@ ps = gs.PlayerArray[i];
        APlayerController@ pc = ps is null ? null : cast<APlayerController>(ps.GetOwner());
        if (pc is null || pc.IsLocalController()) continue;
        names += (n++ > 0 ? ", " : "") + ps.PlayerName;
    }
    return names;
}

void SaveNow(AShooterGameMode@ gm) {
    gm.SaveWorld(false, false);
    lastSave = ark::Time();
    print("netplay: island saved");
}

void DedicatedTick(AShooterGameMode@ gm) {
    if (gm is null) {
        if (renderingOff) SetRendering(true);
        // main menu: host (again after a failed attempt or a crash of the map, every 30 s at most)
        if (InMainMenu() && ark::Time() - hostAskedAt > 30) {
            hostAskedAt = ark::Time();
            Host();
        }
        return;
    }
    if (lastSave == 0) lastSave = ark::Time();
    SetRendering(false);
    // The single-player save gives the host its survivor back on load: leave it asleep where it
    // stands, as the game leaves a player who logged out.
    APlayerController@ me = cast<APlayerController>(ark::GetPlayerController());
    AShooterCharacter@ body = me is null ? null : cast<AShooterCharacter>(me.Pawn);
    if (body !is null) {
        me.UnPossess();
        body.SetSleeping(true, false);
        print("netplay: the server's own survivor is asleep (the server plays no one)");
    }
    int n;
    string names = RemotePlayers(n);
    if (names != playerList) {
        print("netplay: players (" + n + "): " + (n == 0 ? "-" : names));
        playerList = names;
    }
    status.Text = ark::Tr("Dedicated server. Players: ") + n + (n > 0 ? " (" + names + ")" : "");
    if (saveMinutes > 0 && ark::Time() - lastSave > saveMinutes * 60) SaveNow(gm);
}

// ---------------------------------------------------------------- lifecycle

void Tick() {
    ShowServer();
    AShooterGameMode@ gm = HostedMode();
    if (dedicated) DedicatedTick(gm);
    if (gm is null) return;
    FixSlots(gm);
    ApplySettings(gm);
    ApplyLeash();
}

void OnLoad() {
    ark::HookNative("_ZN11AShooterHUD20CanShowMultiUseUIForEP6AActorR6TArrayI14FMultiUseEntry17FDefaultAllocatorE",
                    function(ark::NativeCall@ c) {
        if (c.Arg(0) == 0) c.SetReturn(0);  // remote player on the server: no HUD, nothing to show
    });
    // A joining player whose saved data matches a player already in the game (same account id,
    // e.g. a cloned emulator) gets the old one kicked with a control message to its connection;
    // for the host itself there is no connection (null) -> skip the message instead of crashing.
    ark::HookNative("_ZN18FNetControlMessageILh20EE4SendEP14UNetConnectionRhR7FString", function(ark::NativeCall@ c) {
        if (c.Arg(0) == 0) { c.SetReturn(0); print("netplay: kick message to the local player skipped"); }
    });
    // A client finished loading and asks to be let in: without a pawn the game shows the spawn
    // screen of a NEW survivor. Give returning players their saved one first.
    ark::HookNative("_ZN24AShooterPlayerController36DoServerCheckUnfreeze_ImplementationEv", function(ark::NativeCall@ c) {
        AShooterPlayerController@ pc = cast<AShooterPlayerController>(c.Object(0));
        if (dedicated && pc !is null && pc.IsLocalController()) { c.SetReturn(0); return; }  // the server has no survivor
        if (RestoreSurvivor(pc)) c.SetReturn(0);
    });
    // The pull-back of remote players: skipped with the leash off; with the map loaded around
    // every player only its distance test is kept (every tile "contains" every player).
    ark::HookNative("_ZN16AShooterGameMode32ListenServerClampPlayerLocationsEv", function(ark::NativeCall@ c) {
        if (leashOff || dedicated) { c.SetReturn(0); return; }
        if (!streamAll || points == 0) return;
        inClamp = true;
        c.CallOriginal();
        inClamp = false;
    });
    ark::HookNative("_ZNK7AVolume16EncompassesPointE7FVectorfPf", function(ark::NativeCall@ c) {
        if (inClamp && cast<ATileStreamingVolume>(c.Object(0)) !is null) c.SetReturn(1);
    });
    streamAll = ark::Config("stream_around_players", true);
    dedicated = ark::Config("dedicated", false);
    saveMinutes = ark::Config("save_minutes", 10.0f);
    points = FMemory_Malloc(MAX_POINTS * 12, 16);
    ark::HookNative("_ZN17UWorldComposition20UpdateStreamingStateEPK7FVectori", StreamingHook);
    leashAddr = mem::Symbol("GListenServerTetherDistanceMultiplier");
    if (leashAddr != 0) leashOriginal = mem::ReadFloat(leashAddr);

    status = win.Label(ark::Tr("Host your island or join a friend."));
    serverLabel = win.Label("");
    ShowServer();
    win.Button(ark::Tr("HOST"), function() { Host(); });
    win.Button(ark::Tr("JOIN"), function() { Join(); });
    win.Button(ark::Tr("LEAVE"), function() { Leave(); });
    win.Button(ark::Tr("SERVER SETTINGS"), function() { serverWin.Show(); });
    win.Check(ark::Tr("Dedicated server"), dedicated, function(bool on) {
        dedicated = on;
        ark::SaveConfig("dedicated", on);
        if (!on) SetRendering(true);
    });
    win.Button(ark::Tr("SAVE THE ISLAND NOW"), function() {
        AShooterGameMode@ gm = HostedMode();
        if (gm !is null) SaveNow(gm);
    });
    BuildServerWindow();
    ark::Every(1, function() { Tick(); });
}

void OnUnload() {
    if (renderingOff) SetRendering(true);
    if (points != 0) { FMemory_Free(points); points = 0; }
    RestoreSettings();
    leashSet = false;
    if (HostedMode() !is null) ApplyLeash();
}
