# ESP32 BLE 舵机开关

这个工程基于乐鑫 ESP-IDF v5.5 的 [MCPWM 舵机例程](https://github.com/espressif/esp-idf/tree/v5.5/examples/peripherals/mcpwm/mcpwm_servo_control)，使用 NimBLE 接收手机的开关指令，由 GPIO18 输出 50 Hz PWM，带动 SG90 180° 定位舵机。

## 接线

| 舵机引脚 | 接到 |
| --- | --- |
| SIG | ESP32 GPIO18 |
| VCC | 外部稳压 5 V 正极 |
| GND | 外部电源负极和 ESP32 GND |

ESP32 用 USB 供电。第一次空载试转，再装上拨动开关的连杆。360° 连续旋转版无法按本例程定位到开和关两个角度。

## 编译和烧录

在 ESP-IDF v5.5 PowerShell 中进入工程目录。以普通 ESP32 和 COM5 为例：

```powershell
idf.py set-target esp32
idf.py -p COM5 flash monitor
```

把 COM5 换成实际串口。新工程从 `sdkconfig.defaults` 读取 BLE 配置。若沿用已有的 `sdkconfig` 且蓝牙被关闭，用 `idf.py menuconfig` 在 Bluetooth 中启用 NimBLE，并将控制器设为仅 BLE。

## 手机控制

1. 在 nRF Connect 等 BLE 调试工具里扫描并连接 `Ambition`。
2. 打开服务 `2fd50000-de45-4d42-b767-032685611570` 下的特征 `2fd50001-de45-4d42-b767-032685611570`。
3. 选择 Write Request，用 UTF-8 文本写入 `1` 开或 `0` 关。若使用十六进制，分别写 `31` 或 `30`。
4. 读同一个特征可查看最近一次接受的开关指令，初始值为 `0`。实际开关位置取决于舵机和连杆。

上电时舵机停在中位。收到开或关指令后，舵机拨到对应位置，约 500 ms 后回到中位。动作过程中收到新指令会转向新的目标位置，并重新计时。蓝牙断开后舵机会完成回中，设备会重新广播。此例程未启用配对，附近的 BLE 客户端连接后即可操作。

在 [`main/mcpwm_servo_control_example_main.c`](main/mcpwm_servo_control_example_main.c) 顶部直接填写角度整数。`SERVO_OFF_DEG` 是关灯角度（默认 20），`SERVO_ON_DEG` 是开灯角度（默认 160），`SERVO_CENTER_DEG` 是回中角度（默认 90）。例如需要开灯位置为 20°，就把 `SERVO_ON_DEG` 改成 `20`。固件会自动换算成 PWM 脉宽，实际角度以空载试转为准。若方向相反，可以互换开灯和关灯角度。用 `SERVO_HOLD_MS` 调整拨动后多久回中。
