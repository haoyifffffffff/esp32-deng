/*
 * SPDX-FileCopyrightText: 2022-2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdbool.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "driver/mcpwm_prelude.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "servo_switch";
static const char DEVICE_NAME[] = "Ambition";

// 直接填写角度（0～180）。例如关灯位置要 20°，就把 SERVO_OFF_DEG 写成 20。
// 实际角度以舵机和连杆试转为准。
#define SERVO_OFF_DEG                20 // 关灯拨动位置
#define SERVO_ON_DEG                160 // 开灯拨动位置
#define SERVO_CENTER_DEG             90 // 上电和动作结束后的位置
#define SERVO_HOLD_MS               500 // 拨动后保持的时间，单位为毫秒（ms）

// 按 0° = 500 µs、180° = 2500 µs 线性换算，输出四舍五入到整微秒。
#define SERVO_MIN_PULSE_US           500
#define SERVO_MAX_PULSE_US          2500
#define SERVO_MAX_DEG                180
#define SERVO_DEG_TO_US(deg) \
    (SERVO_MIN_PULSE_US + (((SERVO_MAX_PULSE_US - SERVO_MIN_PULSE_US) * (deg) + SERVO_MAX_DEG / 2) / SERVO_MAX_DEG))
#define SERVO_OFF_PULSE_US           SERVO_DEG_TO_US(SERVO_OFF_DEG)
#define SERVO_ON_PULSE_US            SERVO_DEG_TO_US(SERVO_ON_DEG)
#define SERVO_CENTER_PULSE_US        SERVO_DEG_TO_US(SERVO_CENTER_DEG)

_Static_assert(SERVO_OFF_DEG >= 0 && SERVO_OFF_DEG <= SERVO_MAX_DEG, "SERVO_OFF_DEG must be 0 to 180");
_Static_assert(SERVO_ON_DEG >= 0 && SERVO_ON_DEG <= SERVO_MAX_DEG, "SERVO_ON_DEG must be 0 to 180");
_Static_assert(SERVO_CENTER_DEG >= 0 && SERVO_CENTER_DEG <= SERVO_MAX_DEG, "SERVO_CENTER_DEG must be 0 to 180");

#define SERVO_PULSE_GPIO            18
#define SERVO_TIMEBASE_RESOLUTION_HZ 1000000
#define SERVO_TIMEBASE_PERIOD        20000

static const ble_uuid128_t switch_service_uuid =
    BLE_UUID128_INIT(0x70, 0x15, 0x61, 0x85, 0x26, 0x03, 0x67, 0xb7,
                     0x42, 0x4d, 0x45, 0xde, 0x00, 0x00, 0xd5, 0x2f);
static const ble_uuid128_t switch_state_uuid =
    BLE_UUID128_INIT(0x70, 0x15, 0x61, 0x85, 0x26, 0x03, 0x67, 0xb7,
                     0x42, 0x4d, 0x45, 0xde, 0x01, 0x00, 0xd5, 0x2f);

static mcpwm_cmpr_handle_t comparator;
static TaskHandle_t servo_task_handle;
static bool last_switch_on;
static uint8_t own_addr_type;

static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON:
        return "power-on";
    case ESP_RST_BROWNOUT:
        return "brownout";
    case ESP_RST_PANIC:
        return "panic";
    case ESP_RST_SW:
        return "software";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
        return "watchdog";
    default:
        return "other";
    }
}

static int switch_access(uint16_t conn_handle, uint16_t attr_handle,
                         struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        const char value = last_switch_on ? '1' : '0';
        return os_mbuf_append(ctxt->om, &value, sizeof(value)) == 0
               ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    const uint16_t command_len = OS_MBUF_PKTLEN(ctxt->om);
    if (command_len != 1) {
        ESP_LOGW(TAG, "BLE write rejected: conn=%u length=%u (expected 1 byte)",
                 (unsigned)conn_handle, (unsigned)command_len);
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }

    char command;
    uint16_t copied;
    if (ble_hs_mbuf_to_flat(ctxt->om, &command, sizeof(command), &copied) != 0 ||
        copied != sizeof(command)) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    if (command != '0' && command != '1') {
        ESP_LOGW(TAG, "BLE write rejected: conn=%u value=0x%02x (expected ASCII 0 or 1)",
                 (unsigned)conn_handle, (unsigned)(uint8_t)command);
        return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
    }

    const bool turn_on = command == '1';
    const uint32_t pulse_us = turn_on ? SERVO_ON_PULSE_US : SERVO_OFF_PULSE_US;
    ESP_LOGI(TAG, "BLE write: conn=%u value=%c, requested GPIO%d pulse %lu us",
             (unsigned)conn_handle, command, SERVO_PULSE_GPIO, (unsigned long)pulse_us);
    xTaskNotify(servo_task_handle, pulse_us, eSetValueWithOverwrite);
    last_switch_on = turn_on;
    return 0;
}

static const struct ble_gatt_chr_def switch_characteristics[] = {
    {
        .uuid = &switch_state_uuid.u,
        .access_cb = switch_access,
        .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE,
    },
    {0},
};

static const struct ble_gatt_svc_def switch_services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &switch_service_uuid.u,
        .characteristics = switch_characteristics,
    },
    {0},
};

static void advertise(void);

static int gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            ESP_LOGI(TAG, "BLE connected: conn=%u", (unsigned)event->connect.conn_handle);
            break;
        }
        ESP_LOGW(TAG, "BLE connect failed: status=0x%x", (unsigned)event->connect.status);
        advertise();
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGW(TAG, "BLE disconnected: conn=%u reason=0x%x; last command %s",
                 (unsigned)event->disconnect.conn.conn_handle, (unsigned)event->disconnect.reason,
                 last_switch_on ? "ON" : "OFF");
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    }
    return 0;
}

static void advertise(void)
{
    struct ble_hs_adv_fields fields = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids128 = &switch_service_uuid,
        .num_uuids128 = 1,
        .uuids128_is_complete = 1,
        .name = (const uint8_t *)DEVICE_NAME,
        .name_len = sizeof(DEVICE_NAME) - 1,
        .name_is_complete = 1,
    };
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to set advertising data: %d", rc);
        return;
    }

    const struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };
    rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc == 0) {
        ESP_LOGI(TAG, "Advertising as %s", DEVICE_NAME);
    } else {
        ESP_LOGE(TAG, "Failed to start advertising: %d", rc);
    }
}

static void ble_on_reset(int reason)
{
    ESP_LOGW(TAG, "NimBLE host reset: reason=0x%x", (unsigned)reason);
}

static void ble_on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) {
        rc = ble_hs_id_infer_auto(0, &own_addr_type);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to configure BLE address: %d", rc);
        return;
    }
    advertise();
}

static void ble_host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void servo_task(void *arg)
{
    TickType_t wait_ticks = portMAX_DELAY;
    for (;;) {
        uint32_t pulse_us;
        const bool received_command = xTaskNotifyWait(0, 0, &pulse_us, wait_ticks) == pdTRUE;
        if (received_command) {
            wait_ticks = pdMS_TO_TICKS(SERVO_HOLD_MS);
        } else {
            pulse_us = SERVO_CENTER_PULSE_US;
            wait_ticks = portMAX_DELAY;
        }

        esp_err_t err = mcpwm_comparator_set_compare_value(comparator, pulse_us);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to set PWM to %lu us: %s",
                     (unsigned long)pulse_us, esp_err_to_name(err));
        } else if (!received_command) {
            ESP_LOGI(TAG, "Servo returned to center (%lu us)", (unsigned long)pulse_us);
        } else {
            ESP_LOGI(TAG, "Switch position: PWM updated (%lu us), returning to center in %d ms",
                     (unsigned long)pulse_us, SERVO_HOLD_MS);
        }
    }
}

static void servo_init(void)
{
    ESP_LOGI(TAG, "Create timer and operator");
    mcpwm_timer_handle_t timer = NULL;
    mcpwm_timer_config_t timer_config = {
        .group_id = 0,
        .clk_src = MCPWM_TIMER_CLK_SRC_DEFAULT,
        .resolution_hz = SERVO_TIMEBASE_RESOLUTION_HZ,
        .period_ticks = SERVO_TIMEBASE_PERIOD,
        .count_mode = MCPWM_TIMER_COUNT_MODE_UP,
    };
    ESP_ERROR_CHECK(mcpwm_new_timer(&timer_config, &timer));

    mcpwm_oper_handle_t oper = NULL;
    mcpwm_operator_config_t operator_config = {
        .group_id = 0, // operator must be in the same group to the timer
    };
    ESP_ERROR_CHECK(mcpwm_new_operator(&operator_config, &oper));

    ESP_LOGI(TAG, "Connect timer and operator");
    ESP_ERROR_CHECK(mcpwm_operator_connect_timer(oper, timer));

    ESP_LOGI(TAG, "Create comparator and generator from the operator");
    mcpwm_comparator_config_t comparator_config = {
        .flags.update_cmp_on_tez = true,
    };
    ESP_ERROR_CHECK(mcpwm_new_comparator(oper, &comparator_config, &comparator));

    mcpwm_gen_handle_t generator = NULL;
    mcpwm_generator_config_t generator_config = {
        .gen_gpio_num = SERVO_PULSE_GPIO,
    };
    ESP_ERROR_CHECK(mcpwm_new_generator(oper, &generator_config, &generator));

    ESP_ERROR_CHECK(mcpwm_comparator_set_compare_value(comparator, SERVO_CENTER_PULSE_US));

    ESP_LOGI(TAG, "Set generator action on timer and compare event");
    // go high on counter empty
    ESP_ERROR_CHECK(mcpwm_generator_set_action_on_timer_event(generator,
                                                              MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY, MCPWM_GEN_ACTION_HIGH)));
    // go low on compare threshold
    ESP_ERROR_CHECK(mcpwm_generator_set_action_on_compare_event(generator,
                                                                MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, comparator, MCPWM_GEN_ACTION_LOW)));

    ESP_LOGI(TAG, "Enable and start timer");
    ESP_ERROR_CHECK(mcpwm_timer_enable(timer));
    ESP_ERROR_CHECK(mcpwm_timer_start_stop(timer, MCPWM_TIMER_START_NO_STOP));
}

void app_main(void)
{
    const esp_reset_reason_t reset_reason = esp_reset_reason();
    ESP_LOGI(TAG, "Boot: reset=%s (%d), starting servo at center (%d us)",
             reset_reason_name(reset_reason), (int)reset_reason, SERVO_CENTER_PULSE_US);
    servo_init();
    ESP_ERROR_CHECK(xTaskCreate(servo_task, "servo", 3072, NULL, 5, &servo_task_handle) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_LOGI(TAG, "Initializing NVS");
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_LOGI(TAG, "Initializing NimBLE");
    ESP_ERROR_CHECK(nimble_port_init());

    ble_hs_cfg.reset_cb = ble_on_reset;
    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();

    int rc = ble_svc_gap_device_name_set(DEVICE_NAME);
    if (rc == 0) {
        rc = ble_gatts_count_cfg(switch_services);
    }
    if (rc == 0) {
        rc = ble_gatts_add_svcs(switch_services);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to initialize the BLE switch service: %d", rc);
        return;
    }
    ESP_LOGI(TAG, "Starting NimBLE host");
    nimble_port_freertos_init(ble_host_task);
}
