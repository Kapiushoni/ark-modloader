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
}

void OnTick(float dt) {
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
