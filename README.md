# Ambition · ESP32 蓝牙灯光开关

安卓 App 通过低功耗蓝牙（BLE）连接名为 `Ambition` 的 ESP32。点「开灯」或「关灯」，SG90 舵机会拨动灯的机械开关，在目标位置停留后回中。App 可主动断开蓝牙，也能在重连时读取 ESP32 最近接受的开关指令。

## 项目目录

| 目录 | 内容 |
| --- | --- |
| [`mcpwm_servo_control/`](mcpwm_servo_control/) | ESP-IDF 固件，使用 NimBLE 和 MCPWM |
| [`app/舵机/`](app/舵机/) | 手机 App，使用 uni-app x 蒸汽模式 |

## 接线

| SG90 引脚 | 接到 |
| --- | --- |
| SIG | ESP32 GPIO18 |
| VCC | 外部稳压 5 V 电源正极 |
| GND | 外部电源负极和 ESP32 GND |

ESP32 可由 USB 供电。使用 180° 定位舵机，先空载试转，再安装拨动开关的连杆。

## 编译和使用

1. 在 ESP-IDF 终端进入 `mcpwm_servo_control`，以普通 ESP32 和 COM3 为例执行下面的命令。固件已用 ESP-IDF v5.3.6 编译验证。把 `COM3` 换成开发板的实际串口。

   ```powershell
   idf.py set-target esp32
   idf.py -p COM3 flash monitor
   ```

2. 用 **HBuilderX 5.36 或更新版本**打开 `app/舵机`，运行到安卓真机。已用 HBuilderX 5.38 编译验证。打开手机蓝牙并按提示授权。
3. 在 App 点「搜索蓝牙设备」，连接 `Ambition`，等状态回读后即可操作「开灯」和「关灯」。调试时可在 HBuilderX 控制台搜索 `[灯控 BLE]` 查看连接、指令确认和断链日志。

## 修改舵机角度

在 [固件源码](mcpwm_servo_control/main/mcpwm_servo_control_example_main.c) 顶部直接填写 `0` 到 `180` 之间的角度整数。比如开灯位置要 20°，就把 `SERVO_ON_DEG` 改成 `20`。固件会自动把角度换算成 PWM 脉宽。

| 参数 | 默认值 | 用途 |
| --- | ---: | --- |
| `SERVO_OFF_DEG` | 20° | 关灯拨动位置 |
| `SERVO_ON_DEG` | 160° | 开灯拨动位置 |
| `SERVO_CENTER_DEG` | 90° | 上电和动作结束后的位置 |
| `SERVO_HOLD_MS` | 500 ms | 拨动后到回中的等待时间 |

实际角度以空载试转为准。界面状态来自 ESP32 确认的最近一条指令。接线细节和 BLE 协议见 [固件说明](mcpwm_servo_control/README.md) 与 [App 说明](app/舵机/README.md)。
