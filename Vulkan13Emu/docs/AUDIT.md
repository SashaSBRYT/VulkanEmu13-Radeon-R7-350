# Аудит драйвера (етап 1)

Реальний аудит можливий лише на вашому ПК. Після збірки, **без увімкненого шару**:

```bat
dist\x64\v13e_info.exe > report.txt
```

Звіт містить версію loader, видимі шари, GPU, версію API, повний список device extensions і те, що шар зробив би з кожним із шести розширень. Надішліть `report.txt`, якщо потрібне подальше налаштування.

## Що відомо зі сторонніх джерел (не перевірено, інші драйвери або карти)

- Звіт gpuinfo для R7 240 (Windows, 1.2.170, driver 2.0.179) показує `VK_KHR_synchronization2`: https://vulkan.gpuinfo.org/displayreport.php?id=31125
- Звіт для Cape Verde (R7 200 Series, 1.2.178, драйвер 23.11.1): `synchronization2` є, `dynamic_rendering` немає: https://github.com/rvyyv-n/voolkan/pull/4

Отже цілком можливо, що на вашій системі частина розширень виявиться `native`, а шар емулюватиме лише решту. Це нормально.
