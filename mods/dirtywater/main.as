UI::Control modEnabled = UI::Toggle("MOD ENABLED", true);

void OnLoad() {
    ark::HookNative("_ZN17AShooterCharacter16PostWaterMessageEfb", function(ark::NativeCall@ c) {
        UObject@ self = c.Object(0);
        float f = c.FloatArg(0);
        bool  b = (c.Arg(1) & 1 != 0);
        if (modEnabled.get_On() and (f == 100.0f and b == true)) {
            UClass@ poisonClass = ark::LoadClass("/Game/PrimalEarth/CoreBlueprints/Buffs/Buff_DiloPoison.Buff_DiloPoison_C");
            APrimalCharacter@ player = cast<APrimalCharacter>(ark::GetPlayerPawn());
            AShooterGameState::BaseSpawnBuffAndAttachToCharacter(poisonClass, player, 0.0f);
            Toast("You shouldn't have drunk that water...");
        }
    });
}

void Toast(const string text) {
    AShooterPlayerController@ pc = cast<AShooterPlayerController>(ark::GetPlayerController());
    AShooterHUD@ hud = cast<AShooterHUD>(pc.GetShooterHUD());

    hud.AddHUDNotification(FString(text), FColor(0xFFFFFFFF),
     null, null, 3.1f, 1.0f, false, null, 0, EHudNotificationType::NT_Generic, null, FString(""), 0, 0.0f, false
    );
}