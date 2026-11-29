// Шаблон скриптового мода (AngelScript). Скопируй папку template/script в ArkMods под своим
// именем (например ArkMods/super_speed/), поменяй "id" и "name" в mod.json — мод подхватится на
// ходу, перезапуск игры не нужен. Ошибки с номером строки — в ArkMods/loader.log.
// Типы игры называются как в UE C++ (APawn, UCharacterMovementComponent, FVector), поля и функции —
// как в SDK-дампе (панель MODS -> DUMP SDK -> ArkMods/sdk/sdk.txt).
const bool RU = ark::Lang() == "ru";
string T(const string &in en, const string &in ru) { return RU ? ru : en; }

// Переключатель прямо в панели MODS (выбор запоминается сам).
UI::Control enabled = UI::Toggle(T("MY FEATURE", "МОЯ ФУНКЦИЯ"));

// Своё окно (панель MODS -> My Mod -> OPEN >).
UI::Window win(T("My Mod", "Мой мод"));
UI::Control info;

float speed;              // настройка из config.ini (окно SETTINGS, кнопки -/+)
float original = -1;      // что было в игре: вернуть при выключении

void OnLoad() {
    speed = ark::Config("walk_speed", 1200.0f);
    ark::ConfigRange("walk_speed", 100, 5000, 100);   // min, max, шаг
    info = win.Label(T("Hello!", "Привет!"));
    win.Button(T("SAY HELLO", "ПОЗДОРОВАТЬСЯ"), function() {
        print("hello from my mod");                     // пишется в ArkMods/loader.log
        info.Text = T("Hello was logged", "Записано в лог");
    });
}

void OnTick(float dt) {                                 // каждый кадр
    ACharacter@ me = cast<ACharacter>(ark::GetPlayerPawn());   // твой персонаж (null в меню)
    if (me is null) return;
    UCharacterMovementComponent@ move = me.CharacterMovement;  // поле по имени, как в C++
    if (enabled.On) {
        if (original < 0) original = move.MaxWalkSpeed;
        move.MaxWalkSpeed = speed;
    } else if (original >= 0) {
        move.MaxWalkSpeed = original;
        original = -1;
    }
}

// Вызывается перед выгрузкой / перезагрузкой мода.
void OnUnload() {
    ACharacter@ me = cast<ACharacter>(ark::GetPlayerPawn());
    if (original >= 0 && me !is null) me.CharacterMovement.MaxWalkSpeed = original;
}
