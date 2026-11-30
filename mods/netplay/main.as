// Netplay: host the current island as a listen server, or join a friend's by IP.
//
// The mobile game has the engine's networking but was never meant to host players; two things
// on the host need fixing, both done here:
//   - the game session reserves 10 Primal Pass slots out of 8, so every player gets
//     "Free Slots Full." -> the reservation is set to 0 while hosting;
//   - HUD code runs for every player controller on the server and remote players have no HUD
//     (null dereference in AShooterHUD::CanShowMultiUseUIFor) -> a native hook returns false.
//
// The server address is the `server` setting of config.ini (netplay_join.bat on the PC writes it).
const bool RU = ark::Lang() == "ru";
string T(const string &in en, const string &in ru) { return RU ? ru : en; }

UI::Window win("Netplay");
UI::Control status;
UI::Control serverLabel;
string map = ark::Config("map", "M_TheIsland");
int maxPlayers = ark::Config("max_players", 10);

string Server() { return ark::Config("server", ""); }

void ShowServer() {
    string s = Server();
    serverLabel.Text = T("Server: ", "Сервер: ") + (s == "" ? T("not set (netplay_join.bat or config.ini)", "не задан (netplay_join.bat или config.ini)") : s);
}

void Host() {
    status.Text = T("Starting the server...", "Запуск сервера...");
    print("netplay: hosting " + map);
    ark::ExecCommand("open " + map + "?listen");
}

void Join() {
    string s = Server();
    if (s == "") { status.Text = T("Set the server address first.", "Сначала задайте адрес сервера."); return; }
    status.Text = T("Connecting to ", "Подключение к ") + s + "...";
    print("netplay: joining " + s);
    ark::ExecCommand("open " + s);
}

void Leave() {
    ark::ExecCommand("disconnect");
}

// Server side: free slots for everyone, checked every 2 s (the game session is recreated with each map).
void FixSlots() {
    APlayerController@ pc = cast<APlayerController>(ark::GetPlayerController());
    if (pc is null || !UKismetSystemLibrary::IsServer(pc) || UKismetSystemLibrary::IsStandalone(pc)) return;
    AGameModeBase@ gm = UGameplayStatics::GetGameMode(pc);
    AShooterGameSession@ gs = gm is null ? null : cast<AShooterGameSession>(gm.GameSession);
    if (gs is null || (gs.NumReservedSlotsConfig == 0 && gs.MaxPlayers >= maxPlayers)) return;
    gs.NumReservedSlotsConfig = 0;
    if (gs.MaxPlayers < maxPlayers) gs.MaxPlayers = maxPlayers;
    print("netplay: hosting, " + gs.MaxPlayers + " player slots");
    status.Text = T("Hosting. Friends join with your IP.", "Сервер запущен. Друзья подключаются по вашему IP.");
}

void OnLoad() {
    ark::HookNative("_ZN11AShooterHUD20CanShowMultiUseUIForEP6AActorR6TArrayI14FMultiUseEntry17FDefaultAllocatorE",
                    function(ark::NativeCall@ c) {
        if (c.Arg(0) == 0) c.SetReturn(0);  // remote player on the server: no HUD, nothing to show
    });
    // A joining player whose saved data matches a player already in the game (same account id,
    // e.g. a cloned emulator) gets the old one kicked with a control message to its connection;
    // for the host itself there is no connection (null) -> skip the message instead of crashing.
    ark::HookNative("_ZN18FNetControlMessageILh20EE4SendEP14UNetConnectionRhR7FString", function(ark::NativeCall@ c) {
        if (c.Arg(0) == 0) { c.SetReturn(0); print("netplay: kick message to the local player skipped"); }
    });
    status = win.Label(T("Host your island or join a friend.", "Запустите свой остров или подключитесь к другу."));
    serverLabel = win.Label("");
    ShowServer();
    win.Button(T("HOST", "СОЗДАТЬ СЕРВЕР"), function() { Host(); });
    win.Button(T("JOIN", "ПОДКЛЮЧИТЬСЯ"), function() { Join(); });
    win.Button(T("LEAVE", "ОТКЛЮЧИТЬСЯ"), function() { Leave(); });
    ark::Every(2, function() { FixSlots(); ShowServer(); });
}
