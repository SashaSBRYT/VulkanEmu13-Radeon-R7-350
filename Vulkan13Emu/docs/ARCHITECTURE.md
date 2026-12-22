# Архітектура

```
Застосунок → Vulkan Loader → VK_LAYER_V13E_compat → AMD ICD (без змін) → GPU
```

| Компонент | Файли |
|---|---|
| API Layer (узгодження з loader, перехоплення) | `layer_exports`, `layer_procaddr`, `layer_instance` |
| Feature Detection | `capabilities` |
| Extension Compatibility (фільтрація розширень і pNext) | `layer_instance`, `chain` |
| Synchronization2 Translator | `sync2_translate`, `sync2_hooks` |
| Dynamic Rendering Translator | `dynamic_rendering`, `rp_cache` |
| Push Descriptor Translator | `push_descriptor` |
| Copy commands 2, private data | `copy2_hooks`, `private_data*` |
| Resource Management | `tracking`, `resource_hooks` |
| Command Buffer Compatibility | `tracking` (CbTracker), `resource_hooks` |
| Error Handling | `fail_cb` у `sync2_hooks` |
| Logging / Diagnostics | `log`, `tools/v13e_info` |

## Принципи

- Для кожного розширення рішення `native` / `emulated` / `unavailable` приймається за реальними відповідями драйвера (список розширень, feature bits, версія API). Модель GPU ніде не зашита.
- Функція перехоплюється, лише коли розширення емулюється **і** застосунок його увімкнув.
- Емульовані назви розширень і структури `pNext` прибираються перед `vkCreateDevice` драйвера. Ланцюжок застосунку потім відновлюється.
- Те, що не можна перекласти точно, дає помилку. Команди `vkCmd*` не повертають значення, тому помилка запам'ятовується в command buffer і повертається з `vkEndCommandBuffer`.

## Трансляція

**Synchronization2.** Один `VkDependencyInfo` стає одним `vkCmdPipelineBarrier` з об'єднаними stage masks. Це ширша синхронізація, ніж в оригіналі: коректно, але може коштувати продуктивності. Нові прапорці відображаються на ширші старі, невідомі біти відхиляються.

**Dynamic Rendering.** Render pass з `initialLayout == finalLayout`, тобто без неявних переходів. `STORE_OP_NONE` → `STORE`, `LOAD_OP_NONE` → `LOAD`. Framebuffer має розмір зображень і кешується за views; видаляється разом із view.

**Push Descriptor.** Шар тримає «тінь» вмісту push-набору. Кожен push виділяє новий set, записує всю тінь і прив'язує його. Pools скидаються разом із command buffer, тому живуть не менше, ніж команди на GPU. Вартість: один set і один update на кожен push.

## Багатопотоковість

Реєстр і трекери захищені м'ютексами. Стан command buffer не блокується: за специфікацією застосунок сам синхронізує доступ до нього.
