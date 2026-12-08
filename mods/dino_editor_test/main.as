// Spawns Dodo_Super: a Blueprint made in the UE 4.17 editor (tools/ue/ShooterGame, Content/Mods/TestDino) whose
// parent is the game's own Dodo_Character_BP (an editor stand-in made by tools/ue/make_placeholders.py).
// It changes only the name, bite damage and running speed; model, animations, AI and stats are the game's Dodo.

const string kDino = "/Game/Mods/TestDino/Dodo_Super.Dodo_Super_C";

UI::Window win("Editor Dino Test");
UI::Control status = win.Label("");

void Spawn() {
    APrimalCharacter@ me = cast<APrimalCharacter>(ark::GetPlayerPawn());
    APlayerController@ pc = cast<APlayerController>(ark::GetPlayerController());
    if (me is null || pc is null) { status.Text = ark::Tr("Not in game"); return; }
    print("loading " + kDino);
    UClass@ cls = ark::LoadClass(kDino);
    print("loaded: " + (cls is null ? "null" : cls.GetPathName()));
    if (cls is null) { status.Text = "class not found"; print("class not found: " + kDino); return; }
    float yaw = pc.ControlRotation.Yaw;
    float r = yaw * 3.14159265f / 180;
    FVector at = me.K2_GetActorLocation() + FVector(cos(r) * 400, sin(r) * 400, 50);
    print("spawning");
    APrimalDinoCharacter@ dino = APrimalDinoCharacter::SpawnDino(cast<UWorld>(ark::GetWorld()), cls, at,
        FRotator(0, yaw + 180, 0), 1, 0, false, false, 0, false, 1, 0, false, false);
    if (dino is null) { status.Text = "spawn failed"; print("spawn failed"); return; }
    string name = dino.DescriptiveName;
    UPrimalCharacterStatusComponent@ st = dino.MyCharacterStatusComponent;
    status.Text = name + " spawned";
    print("spawned: " + dino.GetPathName() + " name='" + name + "' melee=" + dino.MeleeDamageAmount
        + " run=" + dino.RunningSpeedModifier + " tag=" + dino.DinoNameTag.ToString()
        + " status=" + (st is null ? "none" : "level " + st.GetCharacterLevel())
        + " controller=" + (dino.Controller is null ? "none" : dino.Controller.GetClass().GetName()));
}

bool spawned = false;

void OnLoad() {
    win.Button("SPAWN SUPER DODO", function() { Spawn(); });
    // autotest = true: load the island from the main menu and spawn one once the survivor is there
    if (!ark::Config("autotest", false)) return;
    ark::Every(3.0f, function() {
        if (spawned) return;
        if (ark::GetPlayerPawn() !is null) { spawned = true; Spawn(); return; }
        string level = UGameplayStatics::GetCurrentLevelName(ark::GetWorld(), true);
        if (level.findFirst("MainMenu") >= 0) { print("autotest: opening the island"); ark::ExecCommand("open M_TheIsland"); }
    });
}
