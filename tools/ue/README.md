# Мод из редактора Unreal Engine 4.17

Проект `ShooterGame` здесь собран с настройками сборки самой ARK Mobile: имя проекта ShooterGame,
Android ASTC, ES3.1 + Vulkan, arm64, пакеты unversioned. Поэтому то, что в нём собрано, игра
загружает из пака мода как свои ассеты.

## Один раз
1. Epic Games Launcher → Unreal Engine → Library → версия **4.17** (4.17.2), без исходников и
   символов отладки (~20 ГБ).
2. Открывать редактор через **`open_editor.bat`**. Он задаёт `OPENSSL_ia32cap=~0x20000000`: без этого
   OpenSSL из UE 4.17 падает на новых процессорах Intel (в UE4Editor-XMPP.dll), и из лаунчера
   редактор не запускается.

## Окно (Widget Blueprint)
1. Content Browser → `Content/Mods/<МойМод>` → правый клик → User Interface → Widget Blueprint.
2. Нарисуй окно. Элементам, к которым обращается скрипт, дай понятные имена (`OkButton`, `Title`) —
   по ним их находит `UI::Widget`.
3. Compile → Save.
4. Сборка и пак:
   ```sh
   python -I tools/ue/cook_mod.py <МойМод> mods/<мой_мод>/paks/<мой_мод>.pak
   ```
   Первая сборка долгая (шейдеры движка, ~25 мин), дальше — из кэша (`--no-cook` — только упаковать).
   В пак идут только файлы `Mods/<МойМод>`: всё из движка в игре уже есть.
5. В `mod.json`: `"paks": ["paks/<мой_мод>.pak"]`, `"dependencies": { "arkml.ui": "^1.3" }`.
   В скрипте: `UI::LoadWidget("/Game/Mods/<МойМод>/W_Menu")` — см. `mods/README.md`, раздел UI.

Пример целиком: `Content/Mods/HelloUI/W_Hello` → `mods/ui_editor_test`.

## Классы игры в редакторе
Модуль `Source/ShooterGame` — заготовки всех классов, структур и перечислений `/Script/ShooterGame`
из дампа SDK (MODS → DUMP SDK): поля и функции, видимые блюпринтам, с пустыми телами. В редакторе
можно наследоваться от `PrimalItem`, `PrimalDinoCharacter`, звать функции `ShooterPlayerController`
и т.д.; в игре те же имена ведут к настоящим классам. В пак мода заготовки не попадают.

Один раз нужны компилятор и SDK, которые понимает UE 4.17:
- **Visual Studio 2017 Build Tools** с C++ (`winget install Microsoft.VisualStudio.2017.BuildTools`
  с workload `Microsoft.VisualStudio.Workload.VCTools`) и ключ реестра, по которому его ищет UE:
  `HKCU\SOFTWARE\Microsoft\VisualStudio\SxS\VS7`, значение `15.0` = папка Build Tools 2017;
- **Windows SDK 8.1** (`sdksetup.exe` из архива SDK Microsoft, компонент «Windows Software
  Development Kit»): SDK 10 в UE 4.17 выключен в коде.

Пересобрать заготовки (после нового дампа SDK):
```sh
python -I tools/ue/engine_index.py > work/ue/engine_index.json     # типы установленного движка
dotnet run -c Release --project tools/ue/arkexport -- work/paks classes ShooterGame/Content/ work/ue/scan_all
python -I tools/ue/gen_stubs.py work/sdk/sdk.txt work/ue/engine_index.json work/ue/scan_all/placeholders.json
powershell -File tools/ue/build_stubs.ps1                           # ~3 мин; редактор лучше закрыть
```
Генератор пропускает то, чего нет в обычном UE 4.17 (изменения Wildcard в движке), делегаты и
функции с параметрами, которые блюпринты не умеют, — итог печатается.

Третий файл (`arkexport classes` по всем блюпринтам игры) нужен для компонентов: конструкторы игры
создают свои (у построек `SceneRoot` + `StructureMesh`, у оружия `WeaponMesh1P/3P`, у динозавров
движение `ShooterCharacterMovement` вместо обычного), и заготовки создают те же — с теми же именами
и классами. Без этого блюпринт динозавра, сохранённый в редакторе, роняет игру при загрузке.

Значения по умолчанию у заготовок пустые (нули), а не как в игре. Блюпринт сохраняет только поля,
отличные от родителя, — остальные в игре берутся у настоящего класса.

## ARK Mobile Dev Kit (для моддеров)
Набор для других людей: редактор без компилятора, Python и распаковки игры. Собрать:
```sh
powershell tools/ue/build_stubs.ps1            # если менялись заготовки или ArkPlaceholders
python -I tools/ue/make_devkit.py 0.1.0        # -> dist/ArkDevKit и dist/ArkDevKit-0.1.0.zip (~50 МБ)
```
В нём: готовые DLL заготовок (без `Source`), `arkdevkit.exe` (самодостаточный .NET), батники
`setup.bat` (двойники из своих `.obb` в папке `Game`), `open_editor.bat`, `build_mod.bat <папка>`
(кук + пак + `ModSources/<папка>` → `Mods/<id>`), примеры (`devkit/ModSources` и `Content/Mods`) и
инструкция `devkit/README.md`. Двойники и иконки в набор не входят — это файлы игры.

## Ассеты игры: arkexport (arkdevkit.exe)
`arkexport` — консольная программа на CUE4Parse (библиотека FModel), нужен .NET 10 SDK. Собирается в
`arkdevkit.exe`; кроме команд ниже у неё есть `setup` и `build` для Dev Kit. Папка с игрой может содержать
`.pak` или прямо `.obb` (паки читаются внутри zip, распаковывать не нужно).
Читает паки игры и выгружает: свойства любого ассета (значения по умолчанию блюпринтов игры,
пути к иконкам и моделям) — в JSON, текстуры (ASTC) — в PNG, статические модели — в glTF (.glb).
```sh
python -I tools/ue/extract_paks.py work/obb work/paks          # паки из .obb (zip), ~2.4 ГБ
cd tools/ue/arkexport
dotnet run -c Release -- ../../../work/paks list   ShooterGame/Content/PrimalEarth/Dinos/Dodo/
dotnet run -c Release -- ../../../work/paks json   ShooterGame/Content/PrimalEarth/CoreBlueprints/Resources/PrimalItemResource_Stone.uasset
dotnet run -c Release -- ../../../work/paks export ShooterGame/Content/PrimalEarth/CoreBlueprints/Resources/Icons ../../../work/ue/export
```
## Двойники классов игры в редакторе
Чтобы мод наследовался от блюпринта игры (например, `PrimalItemResource_Stone`) или брал её иконку,
в проекте нужны ассеты по тем же путям `/Game/...`. Их создаёт `make_placeholders.py`:
```sh
python -I tools/ue/make_placeholders.py            # CoreBlueprints: предметы, ресурсы, оружие, баффы (~2500 классов, ~1000 иконок)
python -I tools/ue/make_placeholders.py --prefix ShooterGame/Content/PrimalEarth/Dinos/Dodo/
python -I tools/ue/make_placeholders.py --clean    # пересоздать: удалить двойников прошлого запуска
```
Редактор перед запуском закрыть. Двойник содержит родителя и значения по умолчанию игры (вес, стопку,
иконку, имя...), но без графов, переменных блюпринта, звуков и моделей. В пак мода двойники не попадают
(`cook_mod.py` кукает и пакует только `Content/Mods/<папка>`), в игре используется её настоящий класс,
а мод хранит только то, что в нём изменено.

Скелетные модели (динозавры, персонажи) пока не читаются: Wildcard изменили их формат.
FModel (окна, просмотр) — `work/fmodel/app/FModel.exe`, в нём тоже указывать папку `work/paks`, UE4.17.

## Ограничения
- Изменения Wildcard в самом движке (их поля у `Actor`, `Character` и т.п.) в редакторе не видны.
- Шрифты и текстуры, добавленные в проект, попадают в пак мода и увеличивают его.
