// Example script mod for ArkModLoader. Edit and save while the game runs: it reloads by itself.
// Game types (APawn, UCharacterMovementComponent, FVector...) come straight from the game's
// reflection: names as in UE C++, fields and functions as in the SDK dump (MODS -> DUMP SDK).
UI::Control jump = UI::Toggle("SUPER JUMP");             // rows under the mod in the MODS panel
UI::Control showPos = UI::Toggle("SHOW POSITION", true);

UI::Window win("Script Example");                         // MODS -> Script Example -> OPEN >
UI::Control posLabel;
UI::Control mult;
string posText = "no position";

float origJump = -1;                                      // what the game had, to put it back
string lastWorld;
bool reportedTime = false;

void OnLoad() {
    posLabel = win.Label("Position: -");
    mult = win.Number("JUMP MULTIPLIER", 1, 10, 0.5f, 3);  // min, max, step, value
    win.Button("LOG POSITION", function() { print(posText); });
    UI::OnDraw(@DrawPosition);                            // draw over the game's HUD
    BuildGallery();
}

// ---- every kind of control (arkml.ui 1.2): MODS -> Script Example -> UI Gallery
UI::Window gallery("UI Gallery");
UI::Control choice, slider, input, bar, echo, hidden;
float barValue = 0;

void BuildGallery() {
    gallery.Layout(760);                                  // width; height 0 = full screen height
    gallery.Label("Controls above the first tab are shown on every tab.");
    gallery.Tab("BASIC");
    gallery.Header("Buttons in a row");
    gallery.BeginRow();
    gallery.Button("ONE", function() { echo.Text = "pressed ONE"; });
    gallery.Button("TWO", function() { echo.Text = "pressed TWO"; });
    gallery.Button("THREE", function() { echo.Text = "pressed THREE"; });
    gallery.EndRow();
    echo = gallery.Label("-");
    gallery.Separator();
    gallery.Header("Values");
    gallery.Check("A CHECK", true);
    gallery.Number("A NUMBER", 0, 10, 1, 5);
    choice = gallery.Choice("A CHOICE", "Easy|Normal|Hard", 1, function(int i) { echo.Text = "choice " + i; });
    slider = gallery.Slider("A SLIDER", 0, 100, 5, 40, function(float v) { echo.Text = "slider " + v; });
    gallery.Tab("MORE");
    input = gallery.Input("NAME", "Dodo", function(const string &in s) { echo.Text = "typed: " + s; });
    bar = gallery.Progress("PROGRESS", 0);
    gallery.Image("icon.png", 96, 96);
    gallery.BeginRow();
    gallery.Button("SHOW / HIDE", function() { hiddenShown = !hiddenShown; hidden.Visible = hiddenShown; });
    gallery.Button("RED / WHITE", function() { red = !red; if (red) hidden.Color(1, 0.4f, 0.4f); else hidden.ResetColor(); });
    gallery.EndRow();
    hidden = gallery.Label("Now you see me");
    gallery.Spacer(10);
    gallery.Button("SIDE PANEL", function() { side.Toggle(); });
    // A floating window: stays open next to others and lets touches through to the game.
    side.Layout(470, 400, UI::Right, true);
    side.Header("Floating");
    sideLabel = side.Label("-");
    side.Button("CLOSE", function() { side.Hide(); });
}
bool hiddenShown = true, red = false;
UI::Window side("Side panel");
UI::Control sideLabel;

void TickGallery(float dt) {
    barValue += dt * 0.2f;
    if (barValue > 1) barValue = 0;
    bar.Value = barValue;
    sideLabel.Text = "slider " + slider.Value + ", choice " + choice.Index + ", name " + input.Text;
}

void OnTick(float dt) {
    TickGallery(dt);
    UObject@ world = ark::GetWorld();
    if (world !is null && world.GetName() != lastWorld) {
        lastWorld = world.GetName();
        print("world -> " + lastWorld);
        reportedTime = false;
    }
    ACharacter@ me = cast<ACharacter>(ark::GetPlayerPawn());
    if (me is null) return;
    UCharacterMovementComponent@ move = me.CharacterMovement;

    // Fields are read and written directly.
    if (jump.On) {
        if (origJump < 0) origJump = move.JumpZVelocity;
        move.JumpZVelocity = origJump * mult.Value;
    } else if (origJump >= 0) {
        move.JumpZVelocity = origJump;
        origJump = -1;
    }

    FVector loc = me.K2_GetActorLocation();               // a game function
    posText = "Position: " + loc.ToString();
    posLabel.Text = posText;

    if (!reportedTime) {
        reportedTime = true;
        AShooterPlayerController@ pc = cast<AShooterPlayerController>(ark::GetPlayerController());
        if (pc !is null) print("time of day: " + string(pc.GetTimeOfDayString()));
    }
}

void DrawPosition(float w, float h) {
    if (!showPos.On) return;
    APawn@ me = cast<APawn>(ark::GetPlayerPawn());
    if (me is null) return;
    FVector loc = me.K2_GetActorLocation();
    float s = h / 900;
    UI::DrawRect(20 * s, 105 * s, 470 * s, 48 * s, 0, 0, 0, 0.5f);
    UI::DrawText("X " + formatFloat(loc.X, "", 0, 0) + "   Y " + formatFloat(loc.Y, "", 0, 0) + "   Z " + formatFloat(loc.Z, "", 0, 0),
                 34 * s, 112 * s, 1.6f * s);
}

// Called before the mod is unloaded or reloaded: put things back.
void OnUnload() {
    ACharacter@ me = cast<ACharacter>(ark::GetPlayerPawn());
    if (origJump >= 0 && me !is null) me.CharacterMovement.JumpZVelocity = origJump;
}
