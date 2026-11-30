# ArkModLoader

Загрузчик модов для **ARK: Survival Evolved Mobile 2.0.29** (Android, Unreal Engine 4.17).
Мод — это **папка с `mod.json`**: скрипты на **AngelScript**, нативные библиотеки (`.so`) и
**pak-файлы** с ассетами и блюпринтами. Загрузчик только собирает моды (зависимости, порядок,
горячая перезагрузка), а моды работают с игрой напрямую: классы, поля и функции игры доступны
скриптам так же, как в C++ движка. Меню **MODS** в игре — тоже мод.

*English: mod loader for ARK Mobile 2.0.29 (UE 4.17). A mod is a folder with a mod.json:
AngelScript scripts with direct access to the game's classes, fields and functions (plus hooks on
UFunctions and on any exported C++ function), native libraries and .pak files (own assets and
blueprints), with dependencies and live reload. Installs on the MuMu emulator (Windows installer)
or on a rooted phone (Magisk / Zygisk module).*

> Только для одиночной игры и неофициальных серверов. Проект не связан со Studio Wildcard.
> Файлы игры в репозитории и релизах не распространяются.

## Возможности
- **Моды-папки с манифестом** `mod.json`: зависимости с версиями (`"arkml.ui": "^1.1"`),
  необязательные зависимости, `load_after` / `load_before`, нужная версия загрузчика, иконка.
  Если мод не загрузился, причина видна в меню и в логе (нет зависимости, цикл, ошибка в
  `mod.json` с номером строки). Формат: **[mods/MANIFEST.md](mods/MANIFEST.md)**.
- **Скрипты на AngelScript** с прямым доступом к игре: `APrimalCharacter`, `UCharacterMovementComponent`,
  `FVector`, `UGameplayStatics::GetAllActorsOfClass(...)` — классы, структуры, enum, поля и UFunction
  берутся из рефлексии игры. Поля читаются и пишутся по смещению, `cast<T>()` проверяется.
- **Прямые вызовы и хуки движка:**
  - `ark::Hook("AShooterCharacter.ServerCheckDrinkingWater", ...)` — хук UFunction (pre/post, отмена, параметры);
  - `ark::HookNative("<символ>", ...)` — хук на **любую экспортированную C++-функцию** (аргументы, оригинал, результат);
  - `#pragma native "bool APrimalCharacter::IsAlive() const" "<символ>"` — вызов любой функции движка.
- **Pak-файлы в модах**: свои ассеты и блюпринты (`/Game/Mods/...`) или замена ассетов игры.
  `tools/pak.py` собирает и распаковывает паки (прямо из .obb игры), `tools/uasset.py` правит
  cooked-ассеты без редактора. Пример: `mods/turbo_dodo`.
- **Живая перезагрузка**: новый, изменённый или удалённый мод применяется через пару секунд; моды,
  зависящие от него, перезагружаются вместе с ним. Ошибки скриптов — с файлом и строкой, зависший
  скрипт прерывается через 5 с, игра не падает.
- **Меню MODS** (мод `arkml.modmenu`): иконки, версии, авторы, вкл/выкл, удаление в `ArkMods/.trash`,
  страница мода с его переключателями, окнами и SETTINGS, REFRESH, дамп SDK. Работает как экран
  настроек игры. Русский и английский.
- **Библиотека интерфейса для модов** (мод `arkml.ui`): окна из виджетов игры, переключатели,
  SETTINGS из `config.ini`, рисование поверх HUD, касания — `UI::` в скриптах и C API.
- **Автодополнение в VS Code**: DUMP SDK пишет `ArkMods/sdk/as.predefined` со всеми типами игры и
  API загрузчика (для расширения «AngelScript Language Server»).

## Моды в комплекте
| мод | что делает |
|---|---|
| `arkml.ui` | библиотека интерфейса для модов (нужна меню и модам с окнами) |
| `arkml.modmenu` | меню MODS в главном меню и в игре |
| Cheat Menu | полёт, бессмертие, бесконечные показатели, скорость |
| Spawner | динозавры нужного уровня перед персонажем и ресурсы в инвентарь |
| Teleport | три сохраняемые точки и «вверх на 1000», если застрял |
| Rates | множители XP, приручения, сбора, урона, голода/жажды (на лету) |
| Dirty Water | грязная вода отравляет (авторы: myxazaur, AmberModding) |
| Netplay | игра с друзьями по IP: свой остров как сервер (экспериментально, см. ниже) |
| Hello Menu, Script Example | примеры |

Ещё примеры в репозитории (не ставятся по умолчанию): `mods/examples_as/` (рефлексия, хуки, спавн,
нативные вызовы и хуки, UI), `mods/turbo_dodo` (pak с изменённым блюпринтом + скрипт), `mods/perf`
(консольные переменные движка), шаблоны в `mods/template/`.

## Установка
Готовые архивы — в [Releases](../../releases/latest).

### Телефон (root) — `ArkModLoader-<версия>-magisk.zip`
Нужен телефон **arm64** с Android 7+ и root: **Magisk с включённым Zygisk** или
**KernelSU / APatch + ZygiskNext**.
1. Magisk → Модули → Установить из хранилища → выберите zip.
2. Перезагрузите телефон и запустите игру: в главном меню под EXIT появится пункт MODS.

Файлы игры модуль не меняет и удаляется обычной кнопкой в Magisk. Игру нельзя добавлять в DenyList.

### Эмулятор MuMu Player 12 (Windows) — `ArkModLoader-<версия>.zip`
1. В MuMu включите root: Настройки → Другое → Root-права.
2. Установите [Python 3](https://www.python.org/) с галочкой «Add to PATH».
3. Распакуйте архив и запустите `install.bat`. Удаление: `uninstall.bat`.

Обновление — так же поверх: моды и их настройки сохраняются.

## Игра с друзьями (Netplay, экспериментально)
Один игрок запускает свой остров как сервер, остальные подключаются по IP. Нужна общая сеть:
одна Wi-Fi или виртуальная — [Radmin VPN](https://www.radmin-vpn.com/) (Windows) или ZeroTier
(Windows и Android). У всех — ArkModLoader 1.1.3+ с модом Netplay.

- **Хост на MuMu:** запустить `netplay_host.bat` из архива и не закрывать окно (пробрасывает UDP 7777
  компьютера в эмулятор, делает копию сохранений в `/sdcard/ArkSaveBackups`), затем в игре
  MODS → Netplay → HOST. Друзьям сообщить адрес, который покажет окно (в Radmin — `26.x.x.x`).
- **Игроки:** `netplay_join.bat` → ввести адрес хоста, затем MODS → Netplay → JOIN. На телефоне —
  `server = <адрес>` в `ArkMods/netplay/config.ini`.

Известное: в сетевом режиме игра не узнаёт персонажа хоста из одиночной игры (нужен новый, с новым
именем); у двух копий одного эмулятора одинаковый ID игрока — играть так нельзя.

## Свои моды
Папка с модами: `Android/data/com.studiowildcard.wardrumstudios.ark/files/ArkMods/`

| Путь | Что это |
|---|---|
| `<мод>/mod.json` | описание мода: что в нём есть и что ему нужно |
| `<мод>/*.as` | скрипты (AngelScript) |
| `<мод>/lib/arm64/*.so` | нативные библиотеки |
| `<мод>/paks/*.pak` | ассеты и блюпринты |
| `<мод>/icon.png` | иконка для меню MODS |
| `<мод>/config.ini` | настройки мода |
| `mods.ini`, `loader.log`, `sdk/` | какие моды включены, лог, дамп SDK и `as.predefined` |

- Первый мод за 5 минут: **[mods/QUICKSTART.md](mods/QUICKSTART.md)**.
- Справка по скриптам, хукам, UI, нативным модам и пакам: **[mods/README.md](mods/README.md)**.
- Формат `mod.json`: **[mods/MANIFEST.md](mods/MANIFEST.md)**.

## Структура репозитория
| папка | что там |
|---|---|
| `loader/` | загрузчик (`libarkmodloader.so`): моды, скрипты (`src/script/`), паки, C API (`include/`), AngelScript |
| `mods/` | встроенные моды, примеры, шаблоны, документация для моддеров; `mods/shared/` — общий код мод-библиотек (UMG, текстуры, связь с загрузчиком) |
| `installer/`, `magisk/` | установщик для Windows/MuMu и Magisk/Zygisk-модуль |
| `tools/` | сборка релизов, `deploy.sh` (разработка на MuMu), `pak.py`, `uasset.py`, `make_icons.py`, `netplay/` (реле и туннель для Netplay) |
| `tests/` | тесты разбора `mod.json` (запускаются в CI) |
| `research/` | пробные моды времён исследования игры (не собираются) |
| [NOTES.md](NOTES.md) | журнал разработки: смещения движка, находки, что проверено |
| [CHANGELOG.md](CHANGELOG.md) | изменения по версиям |

## Сборка
Нужны Android NDK r27 и CMake.
```sh
cmake -S loader -B loader/build -G "Unix Makefiles" \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24
cmake --build loader/build
tools/make_dist.sh      # dist/ArkModLoader-<версия>.zip   (установщик для MuMu)
tools/make_magisk.sh    # dist/ArkModLoader-<версия>-magisk.zip
tools/deploy.sh         # разработка: залить загрузчик и моды в MuMu, перезапустить игру, показать лог
```
GitHub Actions (`.github/workflows/build.yml`) на каждый push собирает всё, гоняет тесты и кладёт
архивы в артефакты; тег `v<версия>` (равный `kVersion` в `loader/src/main.cpp`) публикует релиз.

## Как это работает
- **MuMu:** в `libgnustl_shared.so` игры добавляется зависимость на `libarkmodloader.so` (через LIEF,
  на компьютере пользователя). Оригинал сохраняется и возвращается при удалении.
- **Телефон:** Zygisk-модуль подгружает загрузчик в процесс игры. Символы `libUE4.so` загрузчик
  находит через `dl_iterate_phdr` и хеш-таблицы ELF (игра живёт в другом linker namespace).
- Загрузчик перехватывает `UObject::ProcessEvent`, ждёт инициализации движка и загружает моды.
- Скрипты: один движок AngelScript, по модулю на мод. Типы игры регистрируются по требованию —
  только имена, которые встречаются в скриптах (в игре ~5000 типов и ~100 тысяч членов).
- Паки: движок на Android открывает файлы только относительно папки приложения, поэтому pak мода
  копируется в `files/arkml_paks/` и монтируется через `FPakPlatformFile::Mount` выше паков игры.
- Мод-библиотеки дают функции другим модам через **сервисы** (`provide_service` / `get_service`):
  так `arkml.modmenu` строит меню на `arkml.ui`, а `arkml.ui` берёт список модов у загрузчика.

## Лицензия
Copyright (C) 2026 Kapiushoni.

ArkModLoader — свободная программа под лицензией **GNU GPL версии 3 или более поздней**
([LICENSE](LICENSE)): её можно использовать, изменять и распространять, но изменённые версии и
программы на её основе должны распространяться под той же лицензией и вместе с исходным кодом.

Сторонний код сохраняет свои лицензии (все совместимы с GPL):
- `loader/angelscript/` — AngelScript 2.39.0, zlib ([LICENSE](loader/angelscript/LICENSE)); одно изменение описано в `VERSION.txt`;
- `mods/arkml_ui/third_party/stb_image.h` — stb_image 2.34, public domain / MIT;
- `magisk/zygisk/zygisk.hpp` — Zygisk API, разрешительная лицензия в начале файла.

Версии до 0.9.0 включительно выпускались под MIT; уже скачанные копии остаются под MIT.
