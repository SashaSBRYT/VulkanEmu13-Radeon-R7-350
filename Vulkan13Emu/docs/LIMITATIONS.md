# Що неможливо або не зроблено

## Не може зробити цей шар на вашій конфігурації
| Функція | Причина | Альтернатива |
|---|---|---|
| Заявити Vulkan 1.3 | потрібні всі обов'язкові функції ядра 1.3, зокрема шейдерні | застосунки, що вміють працювати на 1.2 з розширеннями; DXVK 1.10.3 |
| Suspend/resume rendering | `VkRenderPass` не можна розірвати між command buffers | записувати прохід в одному primary buffer |
| `vkCmdBeginRendering` у secondary buffer | `vkCmdBeginRenderPass` дозволено лише в primary | почати в primary, малювати в secondary |
| Шейдерні можливості, яких не має компілятор драйвера | шар не переписує SPIR-V | компілювати шейдери під Vulkan 1.2 |
| Апаратні формати (ASTC HDR тощо) | залежить від GPU | інший формат стиснення (BCn) |

## Відхиляється з помилкою (не реалізовано)
- Variable rate shading, fragment density map, device groups у dynamic rendering.
- Різні image views для depth і stencil.
- Pipeline libraries разом із dynamic rendering без render pass.
- Push descriptors: dynamic buffers, inline uniform blocks, acceleration structures, `pNext` у записах.
- `pNext` у структурах copy_commands2.
- `deviceMask` / `deviceIndex` більше 1 у submit2.

Теоретично частину цього (наприклад, SPIR-V переписування) можна реалізувати, але це окремий великий обсяг роботи.

## Особливості
- Бар'єри ширші за оригінальні.
- Push descriptor емуляція виділяє set на кожен push: можливе навантаження на CPU.
- Кеш render pass не витісняється (росте лише з новими комбінаціями форматів і операцій).
- Помилка в `vkCmd*` стає видимою на `vkEndCommandBuffer`; подробиці в журналі.
- Продуктивність на реальному GPU не вимірювалась.
