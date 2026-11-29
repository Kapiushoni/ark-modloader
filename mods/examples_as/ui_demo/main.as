// A panel toggle, a window with every control kind, and HUD drawing.
UI::Control showPos = UI::Toggle("SHOW POSITION", true);
UI::Window win("UI Demo");
UI::Control posLabel;
UI::Control speed;
int clicks = 0;

void OnLoad() {
    posLabel = win.Label("Position: -");
    win.Button("COUNT", function() {
        clicks++;
        print("button clicked " + clicks + " times");
        posLabel.Text = "Clicked " + clicks + "x";
    });
    win.Check("JUMP HIGH", false, function(bool on) { print("JUMP HIGH -> " + on); });
    speed = win.Number("SPEED", 1, 5, 0.5f, 2, function(float v) { print("SPEED -> " + v); });
    UI::OnDraw(function(float w, float h) {
        if (!showPos.On) return;
        APawn@ p = cast<APawn>(ark::GetPlayerPawn());
        string text = p is null ? "no pawn" : p.K2_GetActorLocation().ToString();
        UI::DrawRect(10, h - 60, 420, 30);
        UI::DrawText("demo: " + text + "  speed " + speed.Value, 16, h - 54);
    });
    print("UI demo ready, SHOW POSITION is " + showPos.On);
}
