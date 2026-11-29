// The pak of this mod adds /Game/Mods/TurboDodo/Dodo_Character_BP: a copy of the game's Dodo
// whose movement component walks at 400 instead of 65 (made by tools/make_turbo_dodo.py).
const string TURBO = "/Game/Mods/TurboDodo/Dodo_Character_BP.Dodo_Character_BP_C";
UI::Window win("Turbo Dodo");
UI::Control status;

void OnLoad() {
    status = win.Label("A dodo from this mod's pak.");
    win.Button("SPAWN TURBO DODO", @Spawn);
}

void Spawn() {
    APawn@ me = cast<APawn>(ark::GetPlayerPawn());
    if (me is null) { status.Text = "Not in game"; return; }
    UClass@ cls = ark::LoadClass(TURBO);   // loaded from the mounted pak
    if (cls is null) { status.Text = "class not found: is paks/turbo_dodo.pak there?"; return; }
    FVector at = me.K2_GetActorLocation() + me.GetActorForwardVector() * 500 + FVector(0, 0, 100);
    ACharacter@ d = cast<ACharacter>(ark::SpawnActor(cls, at.X, at.Y, at.Z, 0));
    status.Text = d is null ? "spawn failed" : "spawned " + d.GetName() + ", walk speed " + d.CharacterMovement.MaxWalkSpeed;
}
