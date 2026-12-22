# Збірка під Windows 10 x64

Інструкція ще не виконувалася на Windows. Якщо щось не збереться, надішліть повний текст помилки.

Потрібно: Visual Studio 2022 (компонент «Desktop development with C++»), CMake 3.24+, Git (для завантаження Vulkan-Headers).

У «x64 Native Tools Command Prompt», з теки проєкту:

```bat
cmake -S . -B build-x64 -A x64
cmake --build build-x64 --config Release
ctest --test-dir build-x64 -C Release --output-on-failure
cmake --install build-x64 --config Release --prefix dist\x64
```

Для 32-бітних застосунків окрема збірка:

```bat
cmake -S . -B build-x86 -A Win32
cmake --build build-x86 --config Release
ctest --test-dir build-x86 -C Release --output-on-failure
cmake --install build-x86 --config Release --prefix dist\x86
```

Якщо заголовки вже є (Vulkan SDK): додайте `-DV13E_VULKAN_INCLUDE_DIR=%VULKAN_SDK%\Include`.

**Без Visual Studio:** викладіть проєкт у свій репозиторій GitHub. Workflow `.github/workflows/windows.yml` (теж ще не запускався) збере x64 та x86 і додасть артефакти.

## Увімкнення

```bat
scripts\run-with-v13e.bat x64 "C:\Games\app\app.exe"
```

Або вручну в одному вікні `cmd`:

```bat
set VK_LAYER_PATH=C:\Vulkan13Emu\dist\x64
set VK_INSTANCE_LAYERS=VK_LAYER_V13E_compat
app.exe
```

- Розрядність шару має збігатися з розрядністю застосунку.
- Не прописуйте шар глобально (системні змінні чи реєстр).
- Loader ігнорує ці змінні для процесів, запущених від адміністратора.
- `VK_LAYER_PATH` замінює стандартний пошук explicit layers (наприклад, validation).
- Програма, запущена через лаунчер, може не успадкувати змінні.
- Не використовуйте в іграх з античитом: сторонній шар може бути сприйнятий як втручання.

## Змінні шару

| Змінна | Значення |
|---|---|
| `V13E_LOG` | `off`, `error`, `warn` (типово), `info`, `debug` |
| `V13E_LOG_FILE` | файл журналу (інакше stderr) |
| `V13E_DISABLE` | назви розширень через кому, які шар не повинен пропонувати |
