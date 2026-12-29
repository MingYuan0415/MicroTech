#define DBG_TAG "main"
#include "mt_log.h"
#ifdef MT_CAMERA_PROBE
    #include "camera_probe.h"
#endif

#include "app_runtime.h"
#if CONFIG_IDF_TARGET_ESP32S31
    #include "app_runtime_power.h"
    #include "bsp_usb_console.h"
    #include "esp_private/startup_internal.h"
    #include "esp_rom_sys.h"
    #include "hal/assist_debug_ll.h"
    #include "soc/reset_reasons.h"
    #if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH
        #include "esp_core_dump.h"
    #endif
#endif

#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"

#include <inttypes.h>

#if CONFIG_IDF_TARGET_ESP32S31
typedef struct boot_trap
{
    uint32_t cause;
    uint32_t pc;
    uint32_t tval;
} boot_trap_t;

/* A double exception can reset the chip before a panic dump is written.
 * IDF resets the debug monitor during SECONDARY init, before USB is up.
 * Save the two hardware trap records during CORE init, latest first. */
static boot_trap_t s_boot_traps[SOC_CPU_CORES_NUM][2];

ESP_SYSTEM_INIT_FN(mt_capture_lockup, CORE, BIT(0), 103)
{
    for (unsigned cpu = 0; cpu < SOC_CPU_CORES_NUM; ++cpu)
    {
        if (esp_rom_get_reset_reason(cpu) != RESET_REASON_CPU_LOCKUP)
        {
            continue;
        }
        for (int i = 0; i < 2; ++i)
        {
            boot_trap_t *trap = &s_boot_traps[cpu][i];
            trap->cause = assist_debug_ll_lockup_get_cause(cpu, i);
            trap->pc = assist_debug_ll_lockup_get_iaddr(cpu, i);
            trap->tval = assist_debug_ll_lockup_get_tval(cpu, i);
        }
    }
    return ESP_OK;
}

static void _boot_log_diagnostics(void)
{
    for (unsigned cpu = 0; cpu < SOC_CPU_CORES_NUM; ++cpu)
    {
        if (esp_rom_get_reset_reason(cpu) != RESET_REASON_CPU_LOCKUP)
        {
            continue;
        }
        for (int i = 0; i < 2; ++i)
        {
            const boot_trap_t *trap = &s_boot_traps[cpu][i];
            LOG_W("lockup cpu=%u trap=%s cause=0x%" PRIx32 " pc=0x%08" PRIx32 " tval=0x%08" PRIx32,
                  cpu, i == 0 ? "latest" : "previous", trap->cause, trap->pc, trap->tval);
        }
    }
#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH
    /* A stored dump can predate this boot or even the installed image. */
    size_t address = 0;
    size_t size = 0;
    esp_err_t result = esp_core_dump_image_get(&address, &size);
    if (result == ESP_ERR_NOT_FOUND)
    {
        return;
    }
    if (result == ESP_OK)
    {
        result = esp_core_dump_image_check();
    }
    if (result == ESP_OK)
    {
        esp_core_dump_summary_t summary = {0};
        result = esp_core_dump_get_summary(&summary);
        if (result == ESP_OK)
        {
            LOG_W("stored coredump bytes=%zu elf=%.9s task=%.16s pc=0x%08" PRIx32,
                  size, (const char *)summary.app_elf_sha256, summary.exc_task, summary.exc_pc);
        }
    }
    if (result != ESP_OK)
    {
        LOG_W("stored coredump unavailable: %s", esp_err_to_name(result));
    }
#endif
}
#endif

static const char *_reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason)
    {
    case ESP_RST_POWERON:
        return "POWERON";
    case ESP_RST_EXT:
        return "EXT";
    case ESP_RST_SW:
        return "SW";
    case ESP_RST_PANIC:
        return "PANIC";
    case ESP_RST_INT_WDT:
        return "INT_WDT";
    case ESP_RST_TASK_WDT:
        return "TASK_WDT";
    case ESP_RST_WDT:
        return "WDT";
    case ESP_RST_DEEPSLEEP:
        return "DEEPSLEEP";
    case ESP_RST_BROWNOUT:
        return "BROWNOUT";
    case ESP_RST_SDIO:
        return "SDIO";
    case ESP_RST_USB:
        return "USB";
    case ESP_RST_JTAG:
        return "JTAG";
    case ESP_RST_EFUSE:
        return "EFUSE";
    case ESP_RST_PWR_GLITCH:
        return "PWR_GLITCH";
    case ESP_RST_CPU_LOCKUP:
        return "CPU_LOCKUP";
    case ESP_RST_UNKNOWN:
    default:
        return "UNKNOWN";
    }
}

static void _log_boot_identity(void)
{
    const esp_app_desc_t *description = esp_app_get_description();
    const esp_partition_t *partition = esp_ota_get_running_partition();
    const uint64_t boot_id = ((uint64_t)esp_random() << 32) ^
                             (uint64_t)esp_random() ^
                             (uint64_t)esp_timer_get_time();

    LOG_I("boot id=%016" PRIx64 " reason=%s version=%s elf=%s partition=%s",
          boot_id,
          _reset_reason_name(esp_reset_reason()),
          description != NULL ? description->version : "unknown",
          esp_app_get_elf_sha256_str(),
          partition != NULL ? partition->label : "unknown");
}

void app_main(void)
{
#if CONFIG_IDF_TARGET_ESP32S31
    const esp_err_t usb = bsp_usb_console_start();
    if (usb != ESP_OK)
    {
        LOG_E("USB CDC unavailable: %s", esp_err_to_name(usb));
    }
#endif
    _log_boot_identity();
#if CONFIG_IDF_TARGET_ESP32S31
    _boot_log_diagnostics();
#endif
    LOG_I("product=%s platform=%s", MT_PRODUCT_NAME, MT_PRODUCT_DEVICE_PLATFORM);
    const esp_err_t result = app_runtime_start();
#if CONFIG_IDF_TARGET_ESP32S31
    bsp_usb_console_ready(result == ESP_OK ? app_runtime_power_usb_restart : NULL);
    if (result == ESP_OK)
    {
        LOG_I("runtime ready: %s", MT_PRODUCT_NAME);
    }
#endif
#ifdef MT_CAMERA_PROBE
    if (result == ESP_OK)
    {
        camera_probe_start();
    }
#endif
    if (result != ESP_OK)
    {
        LOG_E("runtime startup failed: %s", esp_err_to_name(result));
    }
}
