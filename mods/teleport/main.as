// Teleport: three saved points (kept in teleport/config.ini) and an "up" button for when you
// are stuck. MODS panel -> Teleport -> "Teleport" OPEN >.
const bool RU = ark::Lang() == "ru";
string T(const string &in en, const string &in ru) { return RU ? ru : en; }

UI::Window win(T("Teleport", "Телепорт"));
UI::Control status;

class Slot {
    int n;
    UI::Control label;
    Slot(int n) { this.n = n; }
    string Key() const { return "point" + n; }
    void Show() {
        FVector p;
        label.Text = Parse(ark::Config(Key(), "none"), p)
            ? T("POINT ", "ТОЧКА ") + n + ":  " + Fmt(p)
            : T("POINT ", "ТОЧКА ") + n + T(":  empty", ":  пусто");
    }
    void Save() {
        APawn@ me = cast<APawn>(ark::GetPlayerPawn());
        if (me is null) { status.Text = T("Not in game", "Вы не в игре"); return; }
        FVector p = me.K2_GetActorLocation();
        ark::SaveConfig(Key(), formatFloat(p.X, "", 0, 0) + "," + formatFloat(p.Y, "", 0, 0) + "," + formatFloat(p.Z, "", 0, 0));
        Show();
        status.Text = T("Point ", "Точка ") + n + T(" saved", " сохранена");
    }
    void Go() {
        FVector p;
        if (!Parse(ark::Config(Key(), "none"), p)) { status.Text = T("Point ", "Точка ") + n + T(" is empty", " пуста"); return; }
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
    if (me is null) { status.Text = T("Not in game", "Вы не в игре"); return; }
    float yaw = pc is null ? 0 : pc.ControlRotation.Yaw;
    bool ok = me.K2_TeleportTo(p, FRotator(0, yaw, 0));
    status.Text = ok ? T("Teleported to ", "Перемещён в ") + Fmt(p) : T("Teleport blocked here", "Сюда переместиться нельзя");
}

void Up() {
    APawn@ me = cast<APawn>(ark::GetPlayerPawn());
    if (me is null) { status.Text = T("Not in game", "Вы не в игре"); return; }
    TeleportTo(me.K2_GetActorLocation() + FVector(0, 0, 1000));
}

void OnLoad() {
    status = win.Label(T("Save a point, then jump back to it from anywhere.",
                         "Сохраните точку и возвращайтесь в неё откуда угодно."));
    for (int i = 1; i <= 3; i++) {
        Slot s(i);
        slots.insertLast(s);
        s.label = win.Label("");
        s.Show();
        win.Button(T("SAVE HERE AS ", "СОХРАНИТЬ ЗДЕСЬ КАК ") + i, UI::ClickFn(s.Save));
        win.Button(T("GO TO ", "ПЕРЕЙТИ В ") + i, UI::ClickFn(s.Go));
    }
    win.Button(T("UP 1000 (UNSTUCK)", "ВВЕРХ НА 1000 (ЕСЛИ ЗАСТРЯЛ)"), @Up);
}
