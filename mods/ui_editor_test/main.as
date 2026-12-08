// Shows W_Hello, a Widget Blueprint made in the UE 4.17 editor (tools/ue/ShooterGame,
// Content/Mods/HelloUI), cooked for Android and packed into paks/ui_editor_test.pak.
// Its children are found by the names given in the editor: Title (Text), OkButton (Button).

UI::Widget hello;
int clicks = 0;

void Open() {
    if (!hello.Valid) {
        hello = UI::LoadWidget("/Game/Mods/HelloUI/W_Hello");
        hello.OnClick("OkButton", function() {
            clicks++;
            hello.SetText("Title", ark::Tr("Clicked") + ": " + clicks);
            if (clicks >= 3) hello.Hide();
        });
    }
    hello.Show();
}

UI::Window win("Editor UI Test");

void OnLoad() {
    win.Label("A window from the UE editor (W_Hello):");
    win.Button("SHOW", function() { clicks = 0; Open(); });
    win.Button("HIDE", function() { hello.Hide(); });
    ark::Delay(3.0f, function() { Open(); });
}
