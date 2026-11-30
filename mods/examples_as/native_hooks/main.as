#pragma native "float APrimalCharacter::GetMaxHealth() const" "_ZNK16APrimalCharacter12GetMaxHealthEv"
int alive = 0;
void OnLoad() {
    print("hook IsAlive: " + ark::HookNative("_ZNK16APrimalCharacter7IsAliveEv", function(ark::NativeCall@ c) {
        alive++;
        c.CallOriginal();
        if (alive == 1) print("IsAlive on " + (c.Object(0) is null ? "?" : c.Object(0).GetName()) + " -> " + c.Return);
    }));
    print("hook GetMaxHealth: " + ark::HookNative("_ZNK16APrimalCharacter12GetMaxHealthEv", function(ark::NativeCall@ c) {
        c.CallOriginal();
        float real = c.FloatReturn;
        c.SetFloatReturn(999);
        if (real < 0) print("never");
    }));
    ark::Delay(3, function() {
        print("IsAlive calls in 3 s: " + alive);
        APrimalCharacter@ me = cast<APrimalCharacter>(ark::GetPlayerPawn());
        if (me !is null) print("GetMaxHealth through the hook: " + me.GetMaxHealth());
    });
}
