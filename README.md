# ArkModLoader

Загрузчик модов для **ARK: Survival Evolved Mobile 2.0.29** (Android, Unreal Engine 4.17).
Мод — это **папка с `mod.json`**: в ней могут быть скрипты на **AngelScript**, нативные библиотеки
(`.so`) и **pak-файлы** с ассетами и блюпринтами. Загрузчик только собирает моды (зависимости,
порядок, горячая перезагрузка), а моды работают с игрой напрямую: типы, поля и функции игры
доступны скриптам как в C++ движка. В игре есть меню **MODS**.

*English: mod loader for ARK Mobile 2.0.29. A mod is a folder with a mod.json: AngelScript
scripts with direct access to the game's classes, fields and functions, native libraries and
.pak files (own assets / blueprints), dependencies and live reload. MuMu emulator (Windows
installer) or a rooted phone (Magisk/Zygisk module).*

> Только для одиночной игры и неофициальных серверов. Проект не связан со Studio Wildcard.
> Файлы игры в репозитории и релизах не распространяются.

## Возможности
- **Моды-папки с манифестом** `mod.json`: зависимости с версиями (`"arkml.ui": "^1.0"`),
  необязательные зависимости, `load_after` / `load_before`, нужная версия загрузчика. Понятные
  причины, если мод не загрузился (нет зависимости, цикл, ошибка в `mod.json` с номером строки).
  Формат: **[mods/MANIFEST.md](mods/MANIFEST.md)**.
- **Скрипты на AngelScript** с прямым доступом к игре: `APrimalCharacter`, `UCharacterMovementComponent`,
  `FVector`, `UGameplayStatics::GetAllActorsOfClass(...)` — классы, структуры, enum, поля и UFunction
  игры берутся из её рефлексии. Поля читаются и пишутся по смещению, функции вызываются через
  ProcessEvent, `cast<T>()` проверяется. Любую экспортированную функцию движка можно вызвать
  напрямую: `#pragma native "bool APrimalCharacter::IsAlive() const" "_ZNK16APrimalCharacter7IsAliveEv"`.
- **Pak-файлы**: моды добавляют свои ассеты и блюпринты (`/Game/Mods/...`) или заменяют ассеты игры.
  `tools/pak.py` собирает и распаковывает паки, `tools/uasset.py` правит cooked-ассеты без редактора.
- **Нативные моды** на C++ ([`loader/include/arkmod.h`](loader/include/arkmod.h)) — могут
  расширять скрипты своими функциями и предлагать **сервисы** другим модам.
- **Живая перезагрузка:** новый, изменённый или удалённый мод применяется через пару секунд;
  моды, зависящие от него, перезагружаются вместе с ним. Ошибки скриптов — с файлом и строкой,
  зависший скрипт прерывается через 5 с, игра не падает.
- **Меню MODS** (отдельный мод `arkml.modmenu` поверх библиотеки интерфейса `arkml.ui`) на виджетах игры: включение модов, их переключатели,
  окна модов, SETTINGS из `config.ini`, дамп SDK (все классы, поля и функции игры). Русский и английский.
- Моды в комплекте:
  - **Cheat Menu** — полёт, бессмертие, бесконечные показатели, скорость;
  - **Spawner** — динозавры нужного уровня перед персонажем и ресурсы в инвентарь;
  - **Teleport** — три сохраняемые точки и «вверх на 1000», если застрял;
  - **Rates** — множители XP, приручения, сбора, урона, голода/жажды (на лету);
  - **Hello Menu**, **Script Example** — примеры; ещё примеры в `mods/examples_as/` и `mods/turbo_dodo/`
    (pak с изменённым блюпринтом + скрипт).

## Установка

Готовые архивы лежат в [Releases](../../releases/latest).

### Телефон (root) — `ArkModLoader-<версия>-magisk.zip`
Нужен телефон **arm64** с Android 7+ и root: **Magisk с включённым Zygisk** или
**KernelSU / APatch + ZygiskNext**.
1. Magisk → Модули → Установить из хранилища → выберите zip.
2. Перезагрузите телефон и запустите игру: в главном меню под EXIT появится пункт MODS.

Файлы игры модуль не меняет, поэтому удаляется обычной кнопкой в Magisk. Игру нельзя добавлять
в DenyList: в такие приложения модули не загружаются.

### Эмулятор MuMu Player 12 (Windows) — `ArkModLoader-<версия>.zip`
1. В MuMu включите root: Настройки → Другое → Root-права.
2. Установите [Python 3](https://www.python.org/) с галочкой «Add to PATH».
3. Распакуйте архив и запустите `install.bat`. Удаление: `uninstall.bat`.

## Моды
Папка с модами:
`Android/data/com.studiowildcard.wardrumstudios.ark/files/ArkMods/`

| Путь | Что это |
|---|---|
| `<мод>/mod.json` | описание мода: что в нём есть и что ему нужно |
| `<мод>/*.as` | скрипты (AngelScript) |
| `<мод>/lib/arm64/*.so` | нативные библиотеки |
| `<мод>/paks/*.pak` | ассеты и блюпринты |
| `<мод>/config.ini` | настройки мода |
| `mods.ini` | какие моды включены |
| `loader.log` | лог загрузчика |

Первый свой мод: **[mods/QUICKSTART.md](mods/QUICKSTART.md)** (шаблоны в `mods/template/`).
Справка по скриптам и API: **[mods/README.md](mods/README.md)**.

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
То же делает GitHub Actions (`.github/workflows/build.yml`) на каждый push: архивы лежат в артефактах
сборки. Тег `v<версия>` (совпадающий с `kVersion` в `loader/src/main.cpp`) дополнительно публикует релиз.
Устройство загрузчика и найденные смещения движка описаны в [NOTES.md](NOTES.md).

## Как это работает
- **MuMu:** в `libgnustl_shared.so` игры добавляется зависимость на `libarkmodloader.so` (через LIEF,
  на компьютере пользователя). Оригинал сохраняется и возвращается при удалении.
- **Телефон:** Zygisk-модуль подгружает загрузчик в процесс игры при запуске. Символы `libUE4.so`
  загрузчик находит через `dl_iterate_phdr` и хеш-таблицы ELF, потому что игра живёт в другом
  linker namespace.
- Загрузчик перехватывает `UObject::ProcessEvent`, ждёт инициализации движка и загружает моды.
- Скрипты: один движок AngelScript, по модулю на мод. Типы игры регистрируются по требованию:
  загрузчик смотрит, какие имена встречаются в скриптах, и регистрирует только их (в игре ~5000
  типов и ~100 тысяч членов).
- Паки: движок на Android открывает файлы только относительно папки приложения, поэтому pak мода
  копируется в `files/arkml_paks/` и монтируется через `FPakPlatformFile::Mount` с приоритетом
  выше паков игры.

## Лицензия
Copyright (C) 2026 Kapiushoni.

ArkModLoader — свободная программа под лицензией **GNU GPL версии 3 или более поздней**
([LICENSE](LICENSE)): её можно использовать, изменять и распространять, но изменённые версии и
программы на её основе должны распространяться под той же лицензией и вместе с исходным кодом.

Сторонний код в репозитории сохраняет свои лицензии (обе совместимы с GPL):
- `loader/angelscript/` — AngelScript 2.39.0, zlib ([loader/angelscript/LICENSE](loader/angelscript/LICENSE));
  одно изменение описано в `loader/angelscript/VERSION.txt`;
- `magisk/zygisk/zygisk.hpp` — Zygisk API, разрешительная лицензия в начале файла.

Версии до 0.9.0 включительно выпускались под MIT; уже скачанные копии остаются под MIT.
