# ESP32 灯光控制

用手机蓝牙连接 ESP32，控制 SG90 舵机拨动灯的开关。

## 运行

1. 用 HBuilderX **5.36 或更新版本**导入本目录，选择「运行 → 运行到手机或模拟器」，使用 Android 或 iPhone 真机。原生 BLE 使用 [uni-app x 内置蓝牙接口](https://doc.dcloud.net.cn/uni-app-x/api/bluetooth-general.html)。
2. 给已烧录[本项目 ESP32 固件](../../mcpwm_servo_control/README.md)的开发板通电，打开手机蓝牙，按系统提示授权。
3. 在 App 中点「搜索蓝牙设备」，在列表中选择 `Ambition` 并连接。App 读到开关状态后，「开灯」和「关灯」才可操作。
4. 点「断开蓝牙」结束会话。ESP32 继续维持舵机当前的位置。重新连接时，App 会再读取固件状态。

界面显示 ESP32 确认的开关指令状态。灯是否实际亮起取决于舵机、连杆和灯的电源。

### 安卓调试基座

如果控制台出现 `uni.onBluetoothDeviceFound is not a function` 或 `uni.openBluetoothAdapter is not a function`，当前手机调试基座缺少原生蓝牙接口。请退出旧版 HBuilderX，使用 **5.36 或更新版本**打开本项目，选择「运行 → 运行到手机或模拟器 → 运行到 Android App 基座」，让 HBuilderX 更新手机的调试基座。可在 [DCloud 官网](https://www.dcloud.io/hbuilderx.html) 下载 Windows Alpha 版。

### 查看蓝牙日志

真机运行时，在 HBuilderX 控制台搜索 `[灯控 BLE]`。日志包含扫描结果和信号强度、服务发现、灯光状态回读、指令确认、主动断开和意外掉线。蓝牙接口失败时会记录错误码。

## 固件协议

| 项目 | 值 |
| --- | --- |
| 蓝牙广播名 | `Ambition` |
| GATT 服务 UUID | `2fd50000-de45-4d42-b767-032685611570` |
| 开关特征 UUID | `2fd50001-de45-4d42-b767-032685611570` |
| 开灯 / 关灯 | Write Request，单字节 ASCII `1`（`0x31`）或 `0`（`0x30`） |
| 读取状态 | 读取同一特征，响应格式与写入相同 |
