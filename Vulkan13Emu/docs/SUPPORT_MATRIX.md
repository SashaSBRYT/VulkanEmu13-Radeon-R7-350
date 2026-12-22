# Реально підтримуване

«Емуляція» означає: код є й пройшов тести з імітатором/тестовим ICD, але не перевірений на реальному GPU.

## synchronization2
`vkCmdPipelineBarrier2KHR`, `vkCmdSetEvent2KHR`, `vkCmdResetEvent2KHR`, `vkCmdWaitEvents2KHR`, `vkCmdWriteTimestamp2KHR` (рівно один stage), `vkQueueSubmit2KHR` (timeline semaphores, якщо увімкнені; protected, якщо увімкнено), layouts `ATTACHMENT_OPTIMAL` / `READ_ONLY_OPTIMAL`.

## dynamic_rendering (потрібен драйвер Vulkan 1.2)
Begin/End rendering; color, depth, stencil; load/store/clear; color resolve (AVERAGE, SAMPLE_ZERO); depth/stencil resolve у межах режимів драйвера; multiview (якщо увімкнено); pipelines із `VkPipelineRenderingCreateInfo`; secondary command buffers з inheritance rendering info.

## push_descriptor
`vkCmdPushDescriptorSetKHR`, варіант із template; sampler, combined image sampler, sampled/storage image, input attachment, uniform/storage buffer, uniform/storage texel buffer. `maxPushDescriptors` = 32.

## copy_commands2
Усі шість команд (структури без `pNext`).

## private_data, tooling_info
Повністю на боці шару.

## Інші функції, що увійшли в Vulkan 1.3
Шар їх **не емулює**: `maintenance4`, `format_feature_flags2`, `extended_dynamic_state` 1 і 2, `shader_terminate_invocation`, `shader_demote_to_helper_invocation`, `shader_integer_dot_product`, `shader_non_semantic_info`, `zero_initialize_workgroup_memory`, `subgroup_size_control`, `inline_uniform_block`, `pipeline_creation_cache_control`, `pipeline_creation_feedback`, `image_robustness`, `texel_buffer_alignment`, `4444_formats`, `ycbcr_2plane_444_formats`, `texture_compression_astc_hdr`. Якщо драйвер має якесь із них, воно працює напряму, без участі шару. Перевірте звіт `v13e_info`.

Примітка: `push_descriptor` не входить у ядро Vulkan 1.3 (стало ядром у 1.4).
