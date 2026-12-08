// Places StorageBox_Editor: a Blueprint made in the UE 4.17 editor (tools/ue/ShooterGame, Content/Mods/TestStructure)
// whose parent is the game's own StorageBox_Small (an editor stand-in made by tools/ue/make_placeholders.py).
// It changes only the name and the health; the mesh, the inventory and the rest are the game's box.

const string kBox = "/Game/Mods/TestStructure/StorageBox_Editor.StorageBox_Editor_C";

UI::Window win("Editor Structure Test");
UI::Control status = win.Label("");

void Place() {
    APrimalCharacter@ me = cast<APrimalCharacter>(ark::GetPlayerPawn());
    APlayerController@ pc = cast<APlayerController>(ark::GetPlayerController());
    if (me is null || pc is null) { status.Text = ark::Tr("Not in game"); return; }
    print("loading " + kBox);
    UClass@ cls = ark::LoadClass(kBox);
    if (cls is null) { status.Text = "class not found"; print("class not found: " + kBox); return; }
    float yaw = pc.ControlRotation.Yaw;
    float r = yaw * 3.14159265f / 180;
    FVector at = me.K2_GetActorLocation() + FVector(cos(r) * 200, sin(r) * 200, -50);
    print("placing");
    APrimalStructure@ box = cast<APrimalStructure>(ark::SpawnActor(cls, at.X, at.Y, at.Z, yaw + 180));
    if (box is null) { status.Text = "spawn failed"; print("spawn failed"); return; }
    string name = box.DescriptiveName;
    UStaticMeshComponent@ mesh = box.MyStaticMesh;
    APrimalStructureItemContainer@ cont = cast<APrimalStructureItemContainer>(box);
    status.Text = name + " placed";
    print("placed: " + box.GetPathName() + " name='" + name + "' maxhealth=" + box.MaxHealth + " health=" + box.Health
        + " mesh=" + (mesh is null || mesh.StaticMesh is null ? "none" : mesh.StaticMesh.GetPathName())
        + " inventory=" + (cont is null || cont.MyInventoryComponent is null ? "none" : cont.MyInventoryComponent.GetClass().GetName()));
}

bool placed = false;

void OnLoad() {
    win.Button("PLACE EDITOR BOX", function() { Place(); });
    // autotest = true: load the island from the main menu and place one once the survivor is there
    if (!ark::Config("autotest", false)) return;
    ark::Every(3.0f, function() {
        if (placed) return;
        if (ark::GetPlayerPawn() !is null) { placed = true; Place(); return; }
        string level = UGameplayStatics::GetCurrentLevelName(ark::GetWorld(), true);
        if (level.findFirst("MainMenu") >= 0) { print("autotest: opening the island"); ark::ExecCommand("open M_TheIsland"); }
    });
}
