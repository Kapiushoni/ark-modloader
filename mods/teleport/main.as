// Teleport: three saved points (kept in teleport/config.ini) and an "up" button for when you
// are stuck. MODS panel -> Teleport -> "Teleport" OPEN >.

UI::Window win(ark::Tr("Teleport"));
UI::Control status;

class Slot {
    int n;
    UI::Control label;
    Slot(int n) { this.n = n; }
    string Key() const { return "point" + n; }
    void Show() {
        FVector p;
        label.Text = Parse(ark::Config(Key(), "none"), p)
            ? ark::Tr("POINT ") + n + ":  " + Fmt(p)
            : ark::Tr("POINT ") + n + ark::Tr(":  empty");
    }
    void Save() {
        APawn@ me = cast<APawn>(ark::GetPlayerPawn());
        if (me is null) { status.Text = ark::Tr("Not in game"); return; }
        FVector p = me.K2_GetActorLocation();
        ark::SaveConfig(Key(), formatFloat(p.X, "", 0, 0) + "," + formatFloat(p.Y, "", 0, 0) + "," + formatFloat(p.Z, "", 0, 0));
        Show();
        status.Text = ark::Tr("Point ") + n + ark::Tr(" saved");
    }
    void Go() {
        FVector p;
        if (!Parse(ark::Config(Key(), "none"), p)) { status.Text = ark::Tr("Point ") + n + ark::Tr(" is empty"); return; }
        TeleportTo(p + FVector(0, 0, 50));
    }
}
array<Slot@> slots;

string Fmt(const FVector &in p) { return formatFloat(p.X, "", 0, 0) + "  " + formatFloat(p.Y, "", 0, 0) + "  " + formatFloat(p.Z, "", 0, 0); }

bool Parse(const string &in s, FVector &out p) {
    array<string>@ xyz = s.split(",");
    if (xyz.length() != 3) return false;
    uint len;
    p.X = float(parseFloat(xyz[0], len)); if (len == 0) return false;
    p.Y = float(parseFloat(xyz[1], len)); if (len == 0) return false;
    p.Z = float(parseFloat(xyz[2], len)); if (len == 0) return false;
    return true;
}

void TeleportTo(const FVector &in p) {
    APawn@ me = cast<APawn>(ark::GetPlayerPawn());
    APlayerController@ pc = cast<APlayerController>(ark::GetPlayerController());
    if (me is null) { status.Text = ark::Tr("Not in game"); return; }
    float yaw = pc is null ? 0 : pc.ControlRotation.Yaw;
    bool ok = me.K2_TeleportTo(p, FRotator(0, yaw, 0));
    status.Text = ok ? ark::Tr("Teleported to ") + Fmt(p) : ark::Tr("Teleport blocked here");
}

void Up() {
    APawn@ me = cast<APawn>(ark::GetPlayerPawn());
    if (me is null) { status.Text = ark::Tr("Not in game"); return; }
    TeleportTo(me.K2_GetActorLocation() + FVector(0, 0, 1000));
}

void OnLoad() {
    status = win.Label(ark::Tr("Save a point, then jump back to it from anywhere."));
    for (int i = 1; i <= 3; i++) {
        Slot s(i);
        slots.insertLast(s);
        s.label = win.Label("");
        s.Show();
        win.Button(ark::Tr("SAVE HERE AS ") + i, UI::ClickFn(s.Save));
        win.Button(ark::Tr("GO TO ") + i, UI::ClickFn(s.Go));
    }
    win.Button(ark::Tr("UP 1000 (UNSTUCK)"), @Up);
}
