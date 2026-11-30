# Первый мод за 5 минут

## Скрипт (ничего не нужно ставить)

1. Возьми шаблон [`template/script/`](template/script/) — это папка с `mod.json` и `main.as`.
2. Скопируй папку в `ArkMods` под своим именем, например `super_speed`:
   `Android/data/com.studiowildcard.wardrumstudios.ark/files/ArkMods/super_speed/`
   (с ПК на эмулятор: `adb push super_speed /data/local/tmp/` и
   `adb shell cp -r /data/local/tmp/super_speed /sdcard/Android/data/com.studiowildcard.wardrumstudios.ark/files/ArkMods/`).
3. В `mod.json` поменяй `"id"` (латиница, цифры, `_ - .`) и `"name"`.
4. Через пару секунд мод появится в меню **MODS**: переключатель «MY FEATURE», окно и строка «SETTINGS».
5. Меняй `main.as` и сохраняй — мод перезагружается сам. Ошибки с номером строки — в `ArkMods/loader.log`.

Что можно трогать в игре: нажми **DUMP SDK** в меню MODS (лучше уже в игре) и открой
`ArkMods/sdk/sdk.txt`. Класс `PrimalCharacter` там — это `APrimalCharacter` в скрипте, структура
`Vector` — `FVector`; поля и функции — с теми же именами:
```cpp
APrimalCharacter@ me = cast<APrimalCharacter>(ark::GetPlayerPawn());
me.CharacterMovement.MaxWalkSpeed = 1200;
me.K2_TeleportTo(me.K2_GetActorLocation() + FVector(0, 0, 1000), FRotator(0, 0, 0));
```
Подсказки в редакторе: нажми DUMP SDK и скопируй `ArkMods/sdk/as.predefined` в папку мода —
VS Code с расширением «AngelScript Language Server» начнёт подсказывать типы, поля и функции игры.

Справка: [README.md](README.md). Примеры побольше: `spawner/`, `teleport/`, `rates/`, `example/`,
`examples_as/`, `turbo_dodo/` (свой блюпринт в паке).

## C++

Нужен Android NDK (r27). Шаблон: [`template/native/`](template/native/).

Самый простой способ — собрать вместе с загрузчиком: положи `my_mod.cpp` в `mods/my_mod/`,
`mod.json` — туда же (с `"native": ["lib/arm64/libmy_mod.so"]`), добавь `my_mod` в список
`foreach(mod hello_menu cheat_menu perf)` в `loader/CMakeLists.txt` и выполни

```sh
cmake -S loader -B loader/build -G "Unix Makefiles" \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24
cmake --build loader/build
python -I tools/stage_mods.py out my_mod     # out/my_mod/ = mod.json + lib/arm64/libmy_mod.so
```
Папку `out/my_mod` положи в `ArkMods`. Или одной командой для эмулятора: `tools/deploy.sh`.
