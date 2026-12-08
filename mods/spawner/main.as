// Spawner: dinos (with a level) in front of you and resources into your inventory.
// MODS panel -> Spawner -> "Spawner" OPEN >.  Single player / unofficial servers only.

UI::Window win(ark::Tr("Spawner"));
UI::Control status;
UI::Control level;
UI::Control quantity;

// One button: what it spawns or gives (its Click is the button's callback).
class Entry {
    string label, path;
    bool dino;
    Entry(const string &in en, const string &in path, bool dino) {
        label = en;  // shown translated: window texts by arkml.ui, messages via ark::Tr
        this.path = path;
        this.dino = dino;
    }
    void Click() {
        if (dino) SpawnDino(label, "/Game/PrimalEarth/Dinos/" + path + "." + path.substr(path.findLast("/") + 1) + "_C");
        else GiveItem(label, "/Game/PrimalEarth/CoreBlueprints/Resources/PrimalItemResource_" + path + ".PrimalItemResource_" + path + "_C");
    }
}

array<Entry@> DINOS = {
    Entry("DODO", "Dodo/Dodo_Character_BP", true),
    Entry("RAPTOR", "Raptor/Raptor_Character_BP", true),
    Entry("TRIKE", "Trike/Trike_Character_BP", true),
    Entry("STEGO", "Stego/Stego_Character_BP", true),
    Entry("PARASAUR", "Para/Para_Character_BP", true),
    Entry("CARNO", "Carno/Carno_Character_BP", true),
    Entry("REX", "Rex/Rex_Character_BP", true),
    Entry("BRONTO", "Sauropod/Sauropod_Character_BP", true),
    Entry("PTERANODON", "Ptero/Ptero_Character_BP", true),
    Entry("ARGENTAVIS", "Argentavis/Argent_Character_BP", true),
    Entry("DIRE BEAR", "Direbear/Direbear_Character_BP", true),
    Entry("GALLIMIMUS", "Gallimimus/Galli_Character_BP", true)
};
array<Entry@> ITEMS = {
    Entry("WOOD", "Wood", false), Entry("STONE", "Stone", false),
    Entry("FIBER", "Fibers", false), Entry("THATCH", "Thatch", false),
    Entry("FLINT", "Flint", false), Entry("HIDE", "Hide", false),
    Entry("METAL INGOT", "MetalIngot", false), Entry("CRYSTAL", "Crystal", false),
    Entry("OBSIDIAN", "Obsidian", false), Entry("OIL", "Oil", false),
    Entry("POLYMER", "Polymer", false), Entry("SPARKPOWDER", "Sparkpowder", false),
    Entry("CEMENTING PASTE", "ChitinPaste", false)
};

void OnLoad() {
    ark::ConfigRange("dino_level", 1, 150, 5);
    ark::ConfigRange("quantity", 1, 1000, 10);
    status = win.Label(ark::Tr("Dinos appear in front of you."));
    level = win.Number(ark::Tr("DINO LEVEL"), 1, 150, 5, ark::Config("dino_level", 30.0f),
                       function(float v) { ark::SaveConfig("dino_level", v); });
    win.Label(ark::Tr("DINOS"));
    for (uint i = 0; i < DINOS.length(); i++) win.Button(DINOS[i].label, UI::ClickFn(DINOS[i].Click));
    win.Label(ark::Tr("RESOURCES"));
    quantity = win.Number(ark::Tr("QUANTITY"), 1, 1000, 10, ark::Config("quantity", 100.0f),
                          function(float v) { ark::SaveConfig("quantity", v); });
    for (uint i = 0; i < ITEMS.length(); i++) win.Button(ITEMS[i].label, UI::ClickFn(ITEMS[i].Click));
}

APrimalCharacter@ Player() { return cast<APrimalCharacter>(ark::GetPlayerPawn()); }

void SpawnDino(const string &in label, const string &in path) {
    APrimalCharacter@ me = Player();
    APlayerController@ pc = cast<APlayerController>(ark::GetPlayerController());
    if (me is null || pc is null) { status.Text = ark::Tr("Not in game"); return; }
    UClass@ cls = ark::LoadClass(path);
    if (cls is null) { status.Text = ark::Tr(label) + ark::Tr(": not in this version of the game"); return; }
    // 700 units in front of the camera.
    float yaw = pc.ControlRotation.Yaw;
    float r = yaw * 3.14159265f / 180;
    FVector at = me.K2_GetActorLocation() + FVector(cos(r) * 700, sin(r) * 700, 50);
    // SpawnDino sets the dino up like a wild one. Its level parameters are ignored on mobile,
    // so the level is applied afterwards through the status component.
    APrimalDinoCharacter@ dino = APrimalDinoCharacter::SpawnDino(cast<UWorld>(ark::GetWorld()), cls, at,
        FRotator(0, yaw + 180, 0), 1, 0, false, false, 0, false, 1, 0, false, false);
    if (dino is null) @dino = cast<APrimalDinoCharacter>(ark::SpawnActor(cls, at.X, at.Y, at.Z, yaw + 180));
    if (dino is null) { status.Text = ark::Tr(label) + ark::Tr(": spawn failed"); return; }
    UPrimalCharacterStatusComponent@ st = dino.MyCharacterStatusComponent;
    if (st !is null) st.SetBaseLevel(int(level.Value), false);
    status.Text = ark::Tr(label) + ark::Tr(" spawned, level ") + (st is null ? "?" : "" + st.GetCharacterLevel());
}

void GiveItem(const string &in label, const string &in path) {
    APrimalCharacter@ me = Player();
    UPrimalInventoryComponent@ inv = me is null ? null : me.MyInventoryComponent;
    if (inv is null) { status.Text = ark::Tr("Not in game"); return; }
    UClass@ cls = ark::LoadClass(path);
    if (cls is null) { status.Text = ark::Tr(label) + ark::Tr(": not found"); return; }
    int n = int(quantity.Value);
    UPrimalItem@ item = UPrimalItem::AddNewItem(cls, inv, false, false, 0, true, n, false, 0, false, true, false);
    status.Text = item !is null ? n + " x " + ark::Tr(label) : ark::Tr(label) + ark::Tr(": failed");
}
