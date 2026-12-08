// Gives PrimalItem_TestStone: an item Blueprint made in the UE 4.17 editor (tools/ue/ShooterGame,
// Content/Mods/TestItem) with the game's PrimalItem class as its parent, cooked into this mod's pak;
// and PrimalItem_BigStone: a child of the game's own PrimalItemResource_Stone (an editor stand-in made by
// tools/ue/make_placeholders.py) that changes only the name and description; icon, weight, stack are the game's.

const string kItem = "/Game/Mods/TestItem/PrimalItem_TestStone.PrimalItem_TestStone_C";
const string kBigStone = "/Game/Mods/TestItem/PrimalItem_BigStone.PrimalItem_BigStone_C";

UI::Window win("Editor Item Test");
UI::Control status = win.Label("");

void Give(const string &in kItem) {
    APrimalCharacter@ me = cast<APrimalCharacter>(ark::GetPlayerPawn());
    UPrimalInventoryComponent@ inv = me is null ? null : me.MyInventoryComponent;
    if (inv is null) { status.Text = ark::Tr("Not in game"); return; }
    UClass@ cls = ark::LoadClass(kItem);
    if (cls is null) { status.Text = "class not found"; print("class not found: " + kItem); return; }
    UPrimalItem@ item = UPrimalItem::AddNewItem(cls, inv, false, false, 0, true, 5, false, 0, false, true, false);
    if (item is null) { status.Text = "AddNewItem failed"; print("AddNewItem failed"); return; }
    string name = item.DescriptiveNameBase;
    string desc = item.ItemDescription;
    status.Text = "5 x " + name;
    print("given: " + item.GetPathName() + " name='" + name + "' desc='" + desc + "' max=" + item.MaxItemQuantity
        + " weight=" + item.BaseItemWeight + " icon=" + (item.ItemIcon is null ? "none" : item.ItemIcon.GetPathName()));
}

bool given = false;

void OnLoad() {
    win.Button("GIVE TEST STONE", function() { Give(kItem); });
    win.Button("GIVE BIG STONE", function() { Give(kBigStone); });
    // autotest = true: load the island from the main menu and give the item once the survivor is there
    if (!ark::Config("autotest", false)) return;
    ark::Every(3.0f, function() {
        if (given) return;
        if (ark::GetPlayerPawn() !is null) { given = true; Give(kItem); Give(kBigStone); return; }
        string level = UGameplayStatics::GetCurrentLevelName(ark::GetWorld(), true);
        if (level.findFirst("MainMenu") >= 0) { print("autotest: opening the island"); ark::ExecCommand("open M_TheIsland"); }
    });
}
