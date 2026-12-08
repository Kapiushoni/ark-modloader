# Как писать моды для ArkModLoader 1.0

Мод — папка в `ArkMods/` с файлом `mod.json` (формат: **[MANIFEST.md](MANIFEST.md)**). В моде может быть:

| часть | что это | раздел |
|---|---|---|
| `"scripts": "main.as"` | скрипт на AngelScript с прямым доступом к типам игры | [Скрипты](#скрипты-angelscript) |
| `"native": ["lib/arm64/x.so"]` | библиотеки на C++ (NDK, arm64) | [Нативные моды](#нативные-моды-c) |
| `"paks": ["paks/x.pak"]` | ассеты и блюпринты | [Паки](#паки-ассеты-и-блюпринты) |

Загрузчик сам по себе почти ничего не умеет: он собирает моды, грузит их в правильном порядке, перезагружает
при изменении файлов и связывает друг с другом. Работа с игрой — в самих модах, через типы игры.
Даже меню MODS — это мод (`arkml.modmenu`), а интерфейс для модов — библиотека-мод `arkml.ui`: моды, которым нужны окна и переключатели, зависят от неё.

Папка: `/sdcard/Android/data/com.studiowildcard.wardrumstudios.ark/files/ArkMods/`.
Лог: `ArkMods/loader.log` (ошибки скриптов — с файлом, строкой и стеком вызовов).
Панель разработчика (мод `devtools`, MODS → Developer Tools → OPEN): найти объект по имени или классу,
посмотреть и поменять его поля, перейти по ссылкам, вызвать функцию без параметров, выполнить
консольную команду, прочитать конец лога, FPS и память поверх игры (HUD STATS).
Краши: `ArkMods/crashes/crash-<время>.txt` — стек, регистры и виновный мод: тот, чей нативный код
есть в стеке, иначе тот, чей скрипт выполнялся (падение внутри вызова движка из скрипта). Такой мод
остаётся включённым, в меню под ним — «в прошлый раз уронил игру»; сам выключается, только если
уронил игру при запуске два раза подряд (включить обратно — галочкой). Имена функций игры в стеке
дописываются в отчёт при следующем запуске.

---

## Скрипты (AngelScript)

Язык: [AngelScript 2.39](https://www.angelcode.com/angelscript/sdk/docs/manual/doc_script.html) —
синтаксис как у C++/C#, статическая типизация, классы, интерфейсы, лямбды (`function(...) { }`).
**Автодополнение в VS Code:** расширение «AngelScript Language Server» + файл `as.predefined`.
Его пишет игра: меню MODS → DUMP SDK → `ArkMods/sdk/as.predefined` (все классы, поля и функции
игры с именами, как их видит скрипт, плюс `ark::`, `mem::`, `UI::`). Скопируй его в корень папки
мода, открытой в VS Code.

### Жизненный цикл
```cpp
void OnLoad()          { }   // после загрузки (необязательно)
void OnTick(float dt)  { }   // каждый кадр, dt — секунды с прошлого кадра (необязательно)
void OnUnload()        { }   // перед выгрузкой/перезагрузкой: верни игру как было (необязательно)
```
Глобальные переменные инициализируются при загрузке. Мод перезагружается, когда меняется любой
его файл (кроме `*.ini`). `#include "other.as"` — файлы из папки мода.
Весь скриптовый код выполняется в игровом потоке. Вызов дольше 5 секунд прерывается
(«endless loop?»), исключение (`null`, выход за массив) пишется в лог и не роняет игру.

### Типы игры
Все классы, структуры и enum игры доступны по именам как в C++ движка:

| в игре (SDK-дамп) | в скрипте |
|---|---|
| класс `Actor`, `PrimalDinoCharacter` | `AActor@`, `APrimalDinoCharacter@` (наследники Actor — `A`, остальные — `U`) |
| класс `CharacterMovementComponent` | `UCharacterMovementComponent@` |
| структура `Vector`, `Rotator` | `FVector`, `FRotator` (значения) |
| enum `EMovementMode` | `EMovementMode` (`MOVE_Walking`) |
| блюпринт `Dodo_Character_BP_C` | `ADodo_Character_BP_C@` (если класс уже загружен) |

Имена полей и функций — из **SDK-дампа**: меню MODS → DUMP SDK → `ArkMods/sdk/sdk.txt`
(или `ark::DumpSdk("ShooterGame")` из скрипта).

```cpp
ACharacter@ me = cast<ACharacter>(ark::GetPlayerPawn());
if (me is null) return;                                   // в главном меню персонажа нет
me.CharacterMovement.MaxWalkSpeed = 1200;                 // поле — прямо в памяти игры
FVector at = me.K2_GetActorLocation() + FVector(0, 0, 500);   // UFunction
me.K2_TeleportTo(at, FRotator(0, 0, 0));
float hp = cast<APrimalCharacter>(me).MyCharacterStatusComponent.CurrentStatusValues[0];  // массив фикс. размера

array<AActor@> dinos;                                     // out-параметры UFunction -> &out
UGameplayStatics::GetAllActorsOfClass(me, APrimalDinoCharacter::StaticClass(), dinos);   // static -> Класс::

me.Tags.Add(FName("my_tag"));                             // TArray-поле: Num(), [i], Add, RemoveAt, Empty
string s = cast<AShooterPlayerController>(ark::GetPlayerController()).GetTimeOfDayString();  // FString -> string
```

- **Объекты** — указатели (`AActor@`), без подсчёта ссылок, как `UObject*` в C++. Объект может
  исчезнуть (умер, выгрузилась карта, сборщик мусора): храня его дольше кадра, проверяй
  `obj.IsValid()`. Поля читаются напрямую, методы и поля-объекты проверяют объект и бросают
  исключение «object is no longer valid».
- У каждого объекта: `GetName()`, `GetPathName()`, `GetClass()`, `GetOuter()`, `IsA(UClass@)`,
  `IsValid()`, `GetAddress()`; у каждого класса — `X::StaticClass()`.
- **Приведение**: к предку — неявно; к наследнику — `cast<APrimalDinoCharacter>(actor)` (null, если не он).
- **Структуры** (`FVector`, `FTransform`, ...) — значения с правильным копированием движка.
  `FVector`, `FRotator`, `FVector2D`, `FLinearColor` дополнительно: конструктор из чисел,
  `+ - * /`, `Size()`, `ToString()`. `FColor(r, g, b, a = 255)` (байты 0–255) и `FColor(0xAARRGGBB)`.
- **Строки**: `FString`, `FName`, `FText` — типы игры; неявно превращаются в `string` и обратно.
- Типы и члены регистрируются **по требованию**: загрузчик смотрит, какие имена встречаются в
  файлах мода. Поэтому имя поля в строке (`"MaxWalkSpeed"`) его не зарегистрирует — для полей по
  имени из таблиц есть `ark::FieldAddress`.
- Не поддерживаются (пока): `TMap`, `TSet`, делегаты, интерфейсы, soft-ссылки — такие поля и
  функции с такими параметрами просто не видны.

### Нативные функции движка
Любую экспортированную функцию `libUE4.so` можно вызвать напрямую, указав её объявление и символ:
```cpp
#pragma native "bool APrimalCharacter::IsAlive() const" "_ZNK16APrimalCharacter7IsAliveEv"
#pragma native "float AActor::GetDistanceTo(const AActor@) const" "_ZNK6AActor13GetDistanceToEPKS_"
#pragma native "FString FMath::FormatIntToHumanReadable(int)" "_ZN5FMath24FormatIntToHumanReadableEi"
```
`Тип::Имя` — метод (объект передаётся как `this`), иначе — функция в пространстве имён.
Аргументы: числа, `bool`, объекты (`AActor@`), ссылки (`const FVector &in`); результат также
`FString`/`FText`. Структуры **по значению** не поддерживаются. Символы: `nm -D libUE4.so` (из APK игры).
Ошибка в объявлении = падение игры: это прямой вызов, как в C++.

### `ark::` — сервисы загрузчика
| | |
|---|---|
| `print(s)`, `ark::Log(s)` | в `loader.log` с именем мода |
| `ark::ModId()`, `ark::ModDir()`, `ark::Time()` | |
| `ark::Tr(text)` | текст на текущем языке: из `lang/<язык>.txt` мода, других модов или локализации игры (см. «Переводы») |
| `ark::Lang()` | язык текстов модов: `"en"`, `"ru"`, `"de"`, `"pt-BR"`… (`"en"`, если мода `arkml.i18n` нет) |
| `ark::Config(key, def)` | настройка из `config.ini` мода (`string`/`int`/`float`/`bool`); нет ключа — допишется. Ключи `state.*` — внутреннее состояние мода, в SETTINGS не показываются |
| `ark::SaveConfig(key, value)` | записать настройку (остальные строки файла сохраняются) |
| `ark::ConfigRange(key, min, max, step)` | диапазон для окна SETTINGS (кнопки −/+) |
| `ark::Delay(sec, fn)`, `ark::Every(sec, fn)` → id, `ark::Cancel(id)` | таймеры |
| `ark::Hook("Class.Function", pre, post = null)` | хук UFunction: `bool pre(UObject@ self, ark::Params@ p)` (false — отменить вызов), `void post(...)` |
| `ark::OnNewObject(UClass@, fn)` | `void fn(UObject@)` для каждого нового объекта класса (кадром позже) |
| `ark::FindObject(path)`, `ark::LoadObject(path)`, `ark::LoadClass(path)` | `"/Game/PrimalEarth/Dinos/Dodo/Dodo_Character_BP.Dodo_Character_BP_C"` |
| `ark::GetAllObjects(UClass@)` | все живые объекты класса (`array<UObject@>@`) |
| `ark::SpawnActor(UClass@, x, y, z, yaw = 0)` | |
| `ark::GetWorld()`, `ark::GetPlayerController()`, `ark::GetPlayerPawn()` | (`UObject@`: приведи `cast<...>`) |
| `ark::ExecCommand(cmd)`, `ark::DumpSdk(filter = "")` | |
| `ark::FieldAddress(obj, "Field")` | адрес поля по имени (0 — нет такого) |

`ark::HookNative(symbol, fn)` — хук на **любую экспортированную C++-функцию движка**, не только UFunction:
```cpp
ark::HookNative("_ZNK16APrimalCharacter12GetMaxHealthEv", function(ark::NativeCall@ c) {
    c.CallOriginal();                       // без этого оригинал вызовется после обработчика
    c.SetFloatReturn(c.FloatReturn * 2);    // подменить результат
});
```
`ark::NativeCall`: `Arg(i)` / `SetArg(i, v)` — целые и указатели (x0..x7, у методов `Arg(0)` = `this`),
`Object(i)` — аргумент как объект, `FloatArg(i)` / `SetFloatArg`, `DoubleArg(i)` — вещественные (s0..s7),
`CallOriginal()`, `Return` / `SetReturn`, `FloatReturn` / `SetFloatReturn`. Не вызвал оригинал и не задал
результат — оригинал выполнится сам. Ограничения: аргументы только в регистрах (до 8 целых и 8 вещественных),
вызовы не из игрового потока идут в оригинал без скрипта. При выгрузке мода
его обработчики снимаются, мод перезагружается на ходу. Пример: `examples_as/native_hooks`.

`ark::Params` в хуках: `GetFloat/SetFloat`, `GetInt/SetInt`, `GetBool/SetBool`, `GetObject/SetObject`,
`GetString`, `Address(name)`, `Function`.

`mem::` — сырая память: `ReadI8…ReadU64`, `ReadFloat`, `ReadDouble`, `Write…`, `Symbol(mangled)`,
`ToObject(addr)` (объект по адресу, если он живой).

### `UI::` — меню MODS и HUD (мод `arkml.ui`)
В `mod.json`: `"dependencies": { "arkml.ui": "^1.0" }`.
```cpp
UI::Control god = UI::Toggle("GOD MODE");          // строка ON/OFF под модом в MODS (выбор запоминается)
UI::Window win("My Mod");                           // окно, в MODS — строка "OPEN >"
UI::Control lbl = win.Label("text");
win.Button("GO", function() { lbl.Text = "clicked"; });
UI::Control fly = win.Check("FLY", false, function(bool on) { });
UI::Control speed = win.Number("SPEED", 1, 10, 0.5f, 2, function(float v) { });
// god.On, fly.On, speed.Value — читать и писать; win.Show() / Hide() / Toggle() / Visible / Title
UI::OnDraw(function(float w, float h) { UI::DrawRect(10, 10, 200, 30); UI::DrawText("hi", 16, 14); });
UI::OnTouch(function(int phase, int finger, float x, float y) { return false; });  // true на phase 0 — забрать касание
```
Чтобы кнопка знала «свои» данные, передавай метод объекта: `win.Button(label, UI::ClickFn(obj.Click))`
(так сделаны `spawner` и `teleport`).

С `arkml.ui` 1.2 (зависимость `"arkml.ui": "^1.2"`) — больше элементов и раскладка. Пример со всем
этим: окно UI Gallery в `mods/example`.
```cpp
win.Layout(600, 0, UI::Right, true);   // ширина, высота (0 = во весь экран), Center/Left/Right, плавающее
win.Tab("ITEMS");                       // дальше — на этой вкладке; что выше первой вкладки — на всех
win.Header("Раздел"); win.Separator(); win.Spacer(20);
win.BeginRow(); win.Button("A"); win.Button("B"); win.EndRow();   // элементы в ряд
UI::Control mode = win.Choice("MODE", "Easy|Normal|Hard", 1, function(int i) { });  // mode.Index
UI::Control vol = win.Slider("VOLUME", 0, 100, 5, 50, function(float v) { });       // vol.Value
UI::Control name = win.Input("NAME", "Dodo", function(const string &in s) { });     // name.Text
UI::Control bar = win.Progress("LOADING", 0.3f);                                    // bar.Value = 0..1
win.Image("icon.png", 96, 96);                                                      // файл из папки мода
// у любого элемента: .Visible = false, .Enabled = false, .Color(1, 0.4f, 0.4f), .ResetColor(), .Remove()
// у окна: .Clear() — убрать все элементы (для меняющихся списков), .ActiveTab
```
Плавающее окно не закрывает другие и не мешает касаниям игры вокруг себя. Поле ввода на Android
открывает системный диалог ввода; функция получает текст после «Ok». Варианты выбора, заголовки
и вкладки переводятся по `lang/` мода, как и остальные тексты. `UI::DrawText` рисует любой Юникод.
Вид окон (прозрачность, масштаб текста) — MODS → ArkModLoader UI → SETTINGS.
Нативным модам то же доступно через сервис `arkml.ui` версии 3 (`arkml_services.h`).

#### Окна из редактора Unreal (`arkml.ui` 1.3)
Окно можно нарисовать в редакторе UE 4.17 (Widget Blueprint), собрать в пак мода и управлять им
из скрипта. Как собрать — [`tools/ue/README.md`](../tools/ue/README.md); пример — `mods/ui_editor_test`.
```cpp
UI::Widget menu = UI::LoadWidget("/Game/Mods/MyMod/W_Menu");   // класс W_Menu_C из пака мода
menu.OnClick("OkButton", function() { menu.Hide(); });           // имена — из Hierarchy редактора
menu.SetText("Title", "Привет");  menu.GetText("Title");          // TextBlock (у кнопки — текст в ней)
menu.SetVisible("Panel", false);  menu.SetEnabled("OkButton", false);
menu.Show();  menu.Hide();  menu.Toggle();  menu.Visible;  menu.Has("Title");  menu.Valid;
UObject@ title = ark::FindObject(menu.PathOf("Title"));          // сам виджет — для остального через рефлексию
```
Окно создаётся при первом обращении и пересоздаётся после смены карты; заданные тексты,
видимость и обработчики нажатий применяются к нему снова. `Show(z = 500)`: выше меню игры, ниже
окон загрузчика и панели MODS (1000). Когда мод выгружается, его окна убираются.

### Переводы (мод `arkml.i18n`)
Пиши тексты по-английски, а переводы клади в папку мода: `lang/ru.txt`, `lang/de.txt`…
```
# Строка: английский текст = перевод. # — комментарий, 
 — перенос строки, \= — знак «=».
Spawner = Спавнер
DINO LEVEL = УРОВЕНЬ ДИНО
" spawned, level " = ", уровень "        # кавычки сохраняют пробелы по краям
```
- **Окна** (`UI::Window`, кнопки, подписи, переключатели) и название / описание мода в меню MODS
  переводятся сами — в коде остаётся английский.
- Текст, который собираешь в коде, переводи через `ark::Tr("...")`.
- Сначала ищется в файле твоего мода, потом в файлах других модов, потом в локализации самой ARK
  (её английский текст того же ключа: «Wood» → «Дерево», «BACK» → «НАЗАД»).
- Язык меняется на лету (настройка `language` мода «Языки»): окна и меню перестраиваются сами.
  Тексты, которые мод собрал сам, обнови, когда изменится `ark::Lang()`.

Настройки мода «Языки» (`ArkMods/arkml.i18n/config.ini` или его SETTINGS):
`language = game` (язык игры) / `device` (язык телефона) / код (`ru`, `en`, `de`, …);
`game_language = ru` — переключить на этот язык саму ARK (пусто — как есть).

### Связь модов
- Функции другого мода: `import int LibAdd(int, int) from "lib_mod_id";` (и `lib_mod_id` в `dependencies`).
- Общие типы: `shared class` / `shared interface` с одинаковым объявлением в обоих модах.
- Нативный мод может добавить скриптам свои типы и функции (см. ниже).

---

## Нативные моды (C++)
Переводы в нативном моде: сервис `"arkml.i18n"` (`tr(text, owner)`, `lang()`, `revision()`) из
`arkml_services.h`; файлы `lang/<язык>.txt` — как у скриптов.

API: [`loader/include/arkmod.h`](../loader/include/arkmod.h) (версия 4), сервисы:
[`loader/include/arkml_services.h`](../loader/include/arkml_services.h). Шаблон: `template/native/`.

```cpp
#include <arkmod.h>
extern "C" __attribute__((visibility("default"))) int ArkMod_Init(const ArkModAPI* api) {
    if (api->version < 4) return 1;
    api->on_tick(MyTick, nullptr);           // каждый кадр
    api->hook_function("Actor.ReceiveBeginPlay", Pre, nullptr, nullptr);
    return 0;                                // 0 = успех
}
extern "C" __attribute__((visibility("default"))) void ArkMod_Shutdown() { /* вернуть всё как было */ }
```
- Всё, что мод зарегистрировал через API, загрузчик снимает сам при выгрузке. Мод, вызвавший
  `inline_hook`, на ходу не выгружается (изменения — после перезапуска игры).
- `api->mod_dir()` — папка мода; `config_*` — его `config.ini` (ключи `state.*` в SETTINGS не показываются).
- `api->script_engine()` — движок AngelScript: зарегистрируй свои функции/типы в `ArkMod_Init`
  (подключи `angelscript.h` 2.39.0). Они живут, пока загружена библиотека. Так сделан `UI::` в `arkml_ui`.
- `api->provide_service(name, &table)` / `api->get_service(name)` — таблицы функций для других модов.
  Сервис `"loader"` даёт список модов и их настройки (так работает меню MODS).
- Сборка: добавь мод в `loader/CMakeLists.txt` (`foreach(mod ...)`) — готовая `.so` в `loader/build/mods/`;
  `tools/stage_mods.py` собирает папку мода (`lib/arm64/...` по `mod.json`), `tools/deploy.sh` заливает в игру.

---

## Паки (ассеты и блюпринты)
`"paks": ["paks/my.pak"]` — загрузчик копирует пак во внутреннюю память игры и монтирует его с
приоритетом выше паков игры (`1000 + order`). Файлы пака видны движку по их путям:
- **новые ассеты** — свой путь, например `ShooterGame/Content/Mods/MyMod/X.uasset` → `/Game/Mods/MyMod/X`,
  дальше `ark::LoadClass("/Game/Mods/MyMod/X.X_C")` и `ark::SpawnActor(...)`;
- **замена ассета игры** — тот же путь, что в паке игры: пак мода перекрывает его.

Паки игры не зашифрованы и не подписаны (UE 4.17, pak v4). Инструменты:
```sh
python -I tools/pak.py list    main.obb Dinos/Dodo/               # прямо из .obb игры
python -I tools/pak.py extract patch.obb out/ Dinos/Dodo/Dodo_Character_BP
python -I tools/uasset.py props out/.../Dodo_Character_BP.uasset CharMoveComp
python -I tools/uasset.py set   out/.../Dodo_Character_BP.uasset CharMoveComp MaxWalkSpeed 400.0
python -I tools/pak.py create  mods/my_mod/paks/my.pak src/        # src/Mods/MyMod/... -> /Game/Mods/MyMod/...
```
Пример целиком — `mods/turbo_dodo` (пак собирает `tools/make_turbo_dodo.py` из файлов игры).
Свои блюпринты — предметы, варианты динозавров, постройки, окна (Widget Blueprint) — делаются в редакторе
UE 4.17 с **[ARK Mobile Dev Kit](../tools/ue/devkit/README.md)**: наследник класса игры хранит только
изменённые поля, всё остальное в игре берётся у её настоящего класса. `build_mod.bat <папка>` кукает,
пакует и собирает папку мода. Примеры: `ui_editor_test` (окно, `UI::LoadWidget`), `item_editor_test`,
`dino_editor_test`, `structure_editor_test`.
Класс, загруженный в главном меню, сборщик мусора выгрузит при переходе на карту — загружай, когда нужен.

---

Только для одиночной игры и неофициальных серверов.
