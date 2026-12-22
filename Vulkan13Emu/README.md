# Vulkan13Emu

Vulkan API Layer для старих GPU/драйверів (ціль: AMD Radeon R7 350, Windows 10 x64, Adrenalin 22.6.1 Legacy, Vulkan 1.2.170). Шар реалізує частину розширень, що увійшли до новіших версій Vulkan, через механізми Vulkan 1.2 драйвера.

**Це не робить драйвер Vulkan 1.3.** `apiVersion` лишається 1.2. Застосунки, яким потрібен саме Vulkan 1.3 (наприклад, DXVK 2.0+), не запрацюють. Для них на цій карті потрібен DXVK 1.10.3.

## Стан перевірки

| Що | Статус |
|---|---|
| Збірка Linux x64 (GCC 13) | перевірено |
| Модульні тести з імітатором драйвера | перевірено, також під ASan/UBSan/TSan |
| Наскрізний тест: справжній Vulkan Loader 1.3.275 → шар → тестовий ICD | перевірено (Linux) |
| Збірка Windows x64 / x86 (MSVC) | **не перевірено** |
| Radeon R7 350 з AMD ICD | **не перевірено** |
| Рендеринг реальних зображень, Vulkan CTS, Validation Layers | **не перевірено** |

## Що реалізовано

| Розширення | Якщо драйвер його не має |
|---|---|
| `VK_KHR_synchronization2` | трансляція у бар'єри/події/submit Vulkan 1.0–1.2 |
| `VK_KHR_dynamic_rendering` | `VkRenderPass2` + `VkFramebuffer` з кешем |
| `VK_KHR_push_descriptor` | власні descriptor pools на кожен command buffer |
| `VK_KHR_copy_commands2` | старі `vkCmdCopy*` / Blit / Resolve |
| `VK_EXT_private_data` | сховище на боці шару |
| `VK_EXT_tooling_info` | шар звітує про себе |

Якщо драйвер підтримує розширення сам, шар його не чіпає. Деталі: [docs/SUPPORT_MATRIX.md](docs/SUPPORT_MATRIX.md), [docs/LIMITATIONS.md](docs/LIMITATIONS.md).

## Порядок дій на вашому ПК

1. Зібрати: [docs/BUILD_WINDOWS.md](docs/BUILD_WINDOWS.md).
2. Запустити `v13e_info.exe > report.txt` **без** шару: [docs/AUDIT.md](docs/AUDIT.md).
3. Увімкнути для одного застосунку: `scripts\run-with-v13e.bat x64 "C:\шлях\app.exe"`.

AMD ICD, реєстр і системні файли не змінюються. Щоб повернутися до оригіналу, просто запустіть застосунок звичайним способом.

## Структура

```
include/vulkan13emu/   заголовки
src/                   шар і транслятори
layer/                 маніфест і .def (експорт для x86)
tools/v13e_info.cpp    аудит драйвера
tests/                 модульні тести, імітатор драйвера, loader-тест
scripts/  docs/  .github/workflows/
```
