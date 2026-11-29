// Spawner: dinos (with a level) in front of you and resources into your inventory.
// MODS panel -> Spawner -> "Spawner" OPEN >.  Single player / unofficial servers only.
const bool RU = ark::Lang() == "ru";
string T(const string &in en, const string &in ru) { return RU ? ru : en; }

UI::Window win(T("Spawner", "Спавнер"));
UI::Control status;
UI::Control level;
UI::Control quantity;

// One button: what it spawns or gives (its Click is the button's callback).
class Entry {
    string label, path;
    bool dino;
    Entry(const string &in en, const string &in ru, const string &in path, bool dino) {
        label = T(en, ru);
        this.path = path;
        this.dino = dino;
    }
    void Click() {
        if (dino) SpawnDino(label, "/Game/PrimalEarth/Dinos/" + path + "." + path.substr(path.findLast("/") + 1) + "_C");
        else GiveItem(label, "/Game/PrimalEarth/CoreBlueprints/Resources/PrimalItemResource_" + path + ".PrimalItemResource_" + path + "_C");
    }
}

array<Entry@> DINOS = {
    Entry("DODO", "ДОДО", "Dodo/Dodo_Character_BP", true),
    Entry("RAPTOR", "РАПТОР", "Raptor/Raptor_Character_BP", true),
    Entry("TRIKE", "ТРИЦЕРАТОПС", "Trike/Trike_Character_BP", true),
    Entry("STEGO", "СТЕГОЗАВР", "Stego/Stego_Character_BP", true),
    Entry("PARASAUR", "ПАРАЗАВР", "Para/Para_Character_BP", true),
    Entry("CARNO", "КАРНОТАВР", "Carno/Carno_Character_BP", true),
    Entry("REX", "РЕКС", "Rex/Rex_Character_BP", true),
    Entry("BRONTO", "БРОНТОЗАВР", "Sauropod/Sauropod_Character_BP", true),
    Entry("PTERANODON", "ПТЕРАНОДОН", "Ptero/Ptero_Character_BP", true),
    Entry("ARGENTAVIS", "АРГЕНТАВИС", "Argentavis/Argent_Character_BP", true),
    Entry("DIRE BEAR", "ЛЮТЫЙ МЕДВЕДЬ", "Direbear/Direbear_Character_BP", true),
    Entry("GALLIMIMUS", "ГАЛЛИМИМ", "Gallimimus/Galli_Character_BP", true)
};
array<Entry@> ITEMS = {
    Entry("WOOD", "ДЕРЕВО", "Wood", false), Entry("STONE", "КАМЕНЬ", "Stone", false),
    Entry("FIBER", "ВОЛОКНО", "Fibers", false), Entry("THATCH", "СОЛОМА", "Thatch", false),
    Entry("FLINT", "КРЕМЕНЬ", "Flint", false), Entry("HIDE", "ШКУРА", "Hide", false),
    Entry("METAL INGOT", "МЕТАЛЛИЧЕСКИЙ СЛИТОК", "MetalIngot", false), Entry("CRYSTAL", "КРИСТАЛЛ", "Crystal", false),
    Entry("OBSIDIAN", "ОБСИДИАН", "Obsidian", false), Entry("OIL", "НЕФТЬ", "Oil", false),
    Entry("POLYMER", "ПОЛИМЕР", "Polymer", false), Entry("SPARKPOWDER", "ИСКРОВЫЙ ПОРОШОК", "Sparkpowder", false),
    Entry("CEMENTING PASTE", "ЦЕМЕНТИРУЮЩАЯ ПАСТА", "ChitinPaste", false)
};

void OnLoad() {
    ark::ConfigRange("dino_level", 1, 150, 5);
    ark::ConfigRange("quantity", 1, 1000, 10);
    status = win.Label(T("Dinos appear in front of you.", "Динозавры появляются перед вами."));
    level = win.Number(T("DINO LEVEL", "УРОВЕНЬ ДИНО"), 1, 150, 5, ark::Config("dino_level", 30.0f),
                       function(float v) { ark::SaveConfig("dino_level", v); });
    win.Label(T("DINOS", "ДИНОЗАВРЫ"));
    for (uint i = 0; i < DINOS.length(); i++) win.Button(DINOS[i].label, UI::ClickFn(DINOS[i].Click));
    win.Label(T("RESOURCES", "РЕСУРСЫ"));
    quantity = win.Number(T("QUANTITY", "КОЛИЧЕСТВО"), 1, 1000, 10, ark::Config("quantity", 100.0f),
                          function(float v) { ark::SaveConfig("quantity", v); });
    for (uint i = 0; i < ITEMS.length(); i++) win.Button(ITEMS[i].label, UI::ClickFn(ITEMS[i].Click));
}

APrimalCharacter@ Player() { return cast<APrimalCharacter>(ark::GetPlayerPawn()); }

void SpawnDino(const string &in label, const string &in path) {
    APrimalCharacter@ me = Player();
    APlayerController@ pc = cast<APlayerController>(ark::GetPlayerController());
    if (me is null || pc is null) { status.Text = T("Not in game", "Вы не в игре"); return; }
    UClass@ cls = ark::LoadClass(path);
    if (cls is null) { status.Text = label + T(": not in this version of the game", ": нет в этой версии игры"); return; }
    // 700 units in front of the camera.
    float yaw = pc.ControlRotation.Yaw;
    float r = yaw * 3.14159265f / 180;
    FVector at = me.K2_GetActorLocation() + FVector(cos(r) * 700, sin(r) * 700, 50);
    // SpawnDino sets the dino up like a wild one. Its level parameters are ignored on mobile,
    // so the level is applied afterwards through the status component.
    APrimalDinoCharacter@ dino = APrimalDinoCharacter::SpawnDino(cast<UWorld>(ark::GetWorld()), cls, at,
        FRotator(0, yaw + 180, 0), 1, 0, false, false, 0, false, 1, 0, false, false);
    if (dino is null) @dino = cast<APrimalDinoCharacter>(ark::SpawnActor(cls, at.X, at.Y, at.Z, yaw + 180));
    if (dino is null) { status.Text = label + T(": spawn failed", ": не удалось заспавнить"); return; }
    UPrimalCharacterStatusComponent@ st = dino.MyCharacterStatusComponent;
    if (st !is null) st.SetBaseLevel(int(level.Value), false);
    status.Text = label + T(" spawned, level ", ", уровень ") + (st is null ? "?" : "" + st.GetCharacterLevel());
}

void GiveItem(const string &in label, const string &in path) {
    APrimalCharacter@ me = Player();
    UPrimalInventoryComponent@ inv = me is null ? null : me.MyInventoryComponent;
    if (inv is null) { status.Text = T("Not in game", "Вы не в игре"); return; }
    UClass@ cls = ark::LoadClass(path);
    if (cls is null) { status.Text = label + T(": not found", ": не найдено"); return; }
    int n = int(quantity.Value);
    UPrimalItem@ item = UPrimalItem::AddNewItem(cls, inv, false, false, 0, true, n, false, 0, false, true, false);
    status.Text = item !is null ? n + " x " + label : label + T(": failed", ": не получилось");
}
