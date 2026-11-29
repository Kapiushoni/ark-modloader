// Rates: game multipliers (XP, taming, harvesting, damage, hunger/thirst...) for single player.
// Each value multiplies the game's own setting; 1 = unchanged. Saved in rates/config.ini and
// applied whenever a map is loaded. Switching the mod off puts the original values back.
const bool RU = ark::Lang() == "ru";
string T(const string &in en, const string &in ru) { return RU ? ru : en; }

class Rate {
    string label, field;
    float max;
    UI::Control ctl;
    float original;
    Rate(const string &in en, const string &in ru, const string &in field, float max) {
        label = T(en, ru);
        this.field = field;
        this.max = max;
    }
}

// Fields of AShooterGameMode (see the SDK dump).
array<Rate@> RATES = {
    Rate("XP", "ОПЫТ", "XPMultiplier", 20),
    Rate("TAMING SPEED", "СКОРОСТЬ ПРИРУЧЕНИЯ", "TamingSpeedMultiplier", 20),
    Rate("HARVEST AMOUNT", "ДОБЫЧА РЕСУРСОВ", "HarvestAmountMultiplier", 20),
    Rate("PLAYER DAMAGE", "УРОН ИГРОКА", "PlayerDamageMultiplier", 10),
    Rate("PLAYER RESISTANCE", "ЗАЩИТА ИГРОКА", "PlayerResistanceMultiplier", 10),
    Rate("TAMED DINO DAMAGE", "УРОН ПРИРУЧЁННЫХ", "TamedDinoDamageMultiplier", 10),
    Rate("FOOD DRAIN", "РАСХОД ЕДЫ", "PlayerCharacterFoodDrainMultiplier", 5),
    Rate("WATER DRAIN", "РАСХОД ВОДЫ", "PlayerCharacterWaterDrainMultiplier", 5),
    Rate("STAMINA DRAIN", "РАСХОД ВЫНОСЛИВОСТИ", "PlayerCharacterStaminaDrainMultiplier", 5),
    Rate("HEALTH RECOVERY", "ВОССТАНОВЛЕНИЕ ЗДОРОВЬЯ", "PlayerCharacterHealthRecoveryMultiplier", 10)
};

UI::Window win(T("Rates", "Множители"));
AShooterGameMode@ mode;   // the game mode we changed (its own values are in Rate.original)

class Saver {
    string key;
    Saver(const string &in key) { this.key = key; }
    void Changed(float v) { ark::SaveConfig(key, v); }
}
array<Saver@> savers;

void OnLoad() {
    win.Label(T("1.0 = game default. Changes apply at once.", "1.0 = как в игре. Применяется сразу."));
    for (uint i = 0; i < RATES.length(); i++) {
        Rate@ r = RATES[i];
        ark::ConfigRange(r.field, 0, r.max, 0.5f);
        Saver s(r.field);
        savers.insertLast(s);
        r.ctl = win.Number(r.label, 0, r.max, 0.5f, ark::Config(r.field, 1.0f), UI::NumberFn(s.Changed));
    }
    ark::Every(1, @Apply);
}

void Apply() {
    UWorld@ world = cast<UWorld>(ark::GetWorld());
    AShooterGameMode@ gm = world is null ? null : cast<AShooterGameMode>(world.AuthorityGameMode);
    if (gm is null) return;
    if (mode is null || !mode.IsValid() || mode !is gm) {  // a new map: remember its values
        @mode = gm;
        for (uint i = 0; i < RATES.length(); i++) RATES[i].original = mem::ReadFloat(ark::FieldAddress(gm, RATES[i].field));
    }
    for (uint i = 0; i < RATES.length(); i++) {
        uint64 a = ark::FieldAddress(gm, RATES[i].field);
        float want = RATES[i].original * RATES[i].ctl.Value;
        if (abs(mem::ReadFloat(a) - want) > 1e-4f) mem::WriteFloat(a, want);
    }
}

void OnUnload() {
    if (mode is null || !mode.IsValid()) return;
    for (uint i = 0; i < RATES.length(); i++) mem::WriteFloat(ark::FieldAddress(mode, RATES[i].field), RATES[i].original);
}
