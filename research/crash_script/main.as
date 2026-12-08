// Crash test (not bundled): a script whose engine call crashes - the crash handler blames the
// script that was running. MODS -> Crash Test (script) -> OPEN >.
#pragma native "uint64 strlen(uint64)" "strlen"

UI::Window win("Crash Test (script)");

void OnLoad() {
    win.Label("The button crashes the game on purpose.");
    win.Button("CRASH IN AN ENGINE CALL", function() { strlen(0); });
}

// config.ini "crash = yes" crashes on the next check (for automated tests over adb).
float sinceCheck = 0;
void OnTick(float dt) {
    sinceCheck += dt;
    if (sinceCheck < 1) return;
    sinceCheck = 0;
    if (ark::Config("crash", "") == "yes") strlen(0);
}
