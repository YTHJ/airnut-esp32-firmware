# 空气果 Airnut · ESP32 重制固件

把“云服务已停运”的空气果空气监测仪改造成一台完全本地运行的空气监测终端：
ESP32 直接接管 24×16 点阵屏、红外接近/手势、CO₂、温湿度、颗粒物和电池检测，
自带手机端 Web 界面，并通过 MQTT 自动发现接入 Home Assistant。

> **重要声明**
>
> - **本项目固件由 AI 生成，没有实际刷机测试**，仅依据拆机照片、公开资料与人工审阅编写。
> - **空气果硬件参数来自互联网**，包括主控、传感器、点阵驱动芯片的型号与常见用法。
> - **空气果主板和点阵屏是拆机获取的**，不同批次可能存在元件差异。
> - 烧录前请自行核对引脚、电压、时序与传感器型号。因直接刷写、接线或改动硬件造成的任何损失，作者不承担责任。
>
> **Disclaimer**
>
> AI-generated firmware. It has **never been flashed or tested on real hardware**.
> Airnut hardware parameters were sourced from the internet; the Airnut mainboard and
> dot-matrix panel were obtained from teardown. Verify everything before powering up.

---

## 界面预览

以下截图来自浏览器中的真实 Web UI（测试时使用模拟数据），不是效果图：

| 首配 / 热点模式 | 主界面（桌面） |
| --- | --- |
| ![setup](docs/screenshots/setup.png) | ![main](docs/screenshots/main-desktop.png) |

| 设置页 | 手机端 |
| --- | --- |
| ![settings](docs/screenshots/settings.png) | ![mobile](docs/screenshots/main-mobile.png) |

---

## 功能

- **两种机型 × 两种芯片，共 4 个固件**
  - 空气果 gen1：STM32F103VBT6 主板，74HC4514 行选 + SC6617S 列驱动，SenseAir S8
  - 空气果 1S：STM32F407VGT6 主板，HT1632C 点阵驱动，S8-0053 + Plantower PM 模块
  - ESP32-C5 / ESP32-C6 双目标，全部使用 ESP-IDF 5.5
- **24×16 点阵屏**
  - 5 个页面：温度 / 湿度 / CO₂ / PM2.5 / 电量
  - 5×7 字库纵向拉伸 2 倍，底部页指示点，自动轮播
  - 16 级亮度（gen1 使用 4 位时域抖动，1S 使用 HT1632 PWM）
  - 页面切换、亮度、轮播参数可在 Web / Home Assistant 调整
- **红外接近 + 手势**
  - 任意一侧红外触发即判定“有人接近”：点亮屏幕、显示数据、向 HA 上报 occupancy
  - 左右挥手翻页，双侧快速遮挡识别为“轻点”，可反转方向
  - 灵敏度（去抖 350/120/40 ms）、保持时间、接近唤醒均可配置
- **传感器**
  - SenseAir S8：Modbus RTU 9600 8N1，读 CO₂，支持零点校准命令（见注意事项）
  - SHT3x（0x44）/ SHT2x（0x40）：软件 I2C，自动探测，温湿度偏移校准
  - Plantower PMS x003：32 字节帧解析，大气环境 PM1.0 / PM2.5 / PM10（仅 1S）
  - 电池：ADC + 2:1 分压假设，分段锂电百分比
- **联网**
  - 首次开机进入 AP：`Airnut-XXXX` / 密码 `airnut1234` / `192.168.4.1`
  - 配网页扫描 WiFi、输入密码；连接成功后支持 `airnut.local` 与 IP 访问
  - 支持“AP 直连模式”（不接路由器也能用全部本地功能）
  - 掉线重连，45 秒连不上路由器会自动重新打开配置热点
- **Home Assistant**
  - MQTT 自动发现（温度、湿度、CO₂、PM2.5、PM10、电量、信号、有人接近、最近手势）
  - 亮度 number、接近唤醒 switch、CO₂/PM 校准与重启/恢复出厂 button
  - 状态 JSON 每 5 秒发布，接近状态实时发布
- **其他**
  - 所有配置保存在 NVS（掉电不丢），Web 端一键重启 / 恢复出厂 / 清除 WiFi
  - 无需云端，无外网依赖（mDNS 组件仅编译时需要联网拉取）
  - UI 为单文件内嵌 HTML/CSS/JS，不依赖 CDN

---

## 目录结构

```
airnut-esp32/
├── CMakeLists.txt              # 顶层工程，AIRNUT_MODEL=GEN1|1S
├── build.sh                    # 一次构建 4 个变体
├── sdkconfig.defaults
├── main/
│   ├── CMakeLists.txt          # 源文件列表 + 内嵌 index.html
│   ├── idf_component.yml       # espressif/mdns 依赖
│   ├── app_main.cpp            # 启动顺序与手势回调
│   ├── board.h/.cpp            # 引脚表、型号/芯片名、设备 ID
│   ├── state.h/.cpp            # 配置/传感器/运行时状态 + NVS
│   ├── panel.h/.cpp            # 点阵后端：HT1632C 或 4514+串行列驱
│   ├── display.h/.cpp          # 5 页渲染、轮播、接近唤醒
│   ├── sensors.h/.cpp          # S8 / SHT3x / PMS / 电池
│   ├── gesture.h/.cpp          # 红外去抖、点击/滑动、接近保持
│   ├── wifi_mgr.h/.cpp         # AP/STA、扫描、mDNS、重连
│   ├── web_server.h/.cpp       # REST API + 内嵌 Web UI
│   ├── ha_mqtt.h/.cpp          # MQTT + HA discovery
│   ├── font5x7.h               # 5×7 字库
│   └── index.html              # 手机端单页界面（内嵌）
├── docs/
│   ├── HARDWARE.md             # 硬件分析、引脚建议、未验证项
│   └── screenshots/
├── LICENSE                     # MIT
└── README.md
```

---

## 构建

### 环境

- **ESP-IDF v5.5**（ESP32-C5 至少需要 5.5；C6 也使用同一套代码）
- Python 3、CMake、Ninja、xtensa/riscv 工具链（随 IDF 安装）
- 首次构建需要联网，组件管理器会拉取 `espressif/mdns`

```bash
git clone <this-repo> airnut-esp32
cd airnut-esp32

. $IDF_PATH/export.sh

# 方式一：四个变体一起构建
./build.sh

# 方式二：单独构建
idf.py -B build/gen1-c6 -DIDF_TARGET=esp32c6 -DAIRNUT_MODEL=GEN1 build
idf.py -B build/gen1-c5 -DIDF_TARGET=esp32c5 -DAIRNUT_MODEL=GEN1 build
idf.py -B build/1s-c6   -DIDF_TARGET=esp32c6 -DAIRNUT_MODEL=1S   build
idf.py -B build/1s-c5   -DIDF_TARGET=esp32c5 -DAIRNUT_MODEL=1S   build
```

产物：

```
build/<model>-<target>/airnut.bin            # 应用
build/<model>-<target>/bootloader/bootloader.bin
build/<model>-<target>/partition_table/partition-table.bin
```

### 预编译固件（Release）

Release 中附带的 `airnut-firmware-binaries.zip` 包含 4 个变体，由 **ESP-IDF v5.5.1 编译生成**：

```
airnut-firmware/
├── gen1-c6/airnut-gen1-c6-full.bin     # gen1 + ESP32-C6，整片镜像
├── gen1-c5/airnut-gen1-c5-full.bin     # gen1 + ESP32-C5，整片镜像
├── 1s-c6/airnut-1s-c6-full.bin         # 1S   + ESP32-C6，整片镜像
├── 1s-c5/airnut-1s-c5-full.bin         # 1S   + ESP32-C5，整片镜像
└── <variant>/airnut.bin                # 仅应用（bootloader / 分区表同目录）
```

- `*-full.bin` 从 `0x0` 烧录，内含 bootloader、分区表和应用程序，适合空白芯片首次烧录。
- 分区表为 4 MB Flash 的单 factory 应用（不含 OTA），换用其他 Flash 容量的模组请重新编译。
- 这些二进制与源码一样 **没有在真机上刷写验证**。

```bash
# C6
esptool.py --chip esp32c6 -p /dev/ttyUSB0 -b 460800 write_flash 0x0 airnut-gen1-c6-full.bin
# C5（esptool 4.x 对 C5 建议加 --no-stub）
esptool.py --chip esp32c5 -p /dev/ttyUSB0 -b 460800 --no-stub write_flash 0x0 airnut-gen1-c5-full.bin
```

### 烧录

```bash
idf.py -B build/1s-c6 -p /dev/ttyUSB0 flash monitor
```

ESP32-C6 / C5 开发板通常板载 USB Serial/JTAG，可直接用 USB 线烧录。
自制板请确认 3.3 V 供电、EN/BOOT 引脚与下载电路。

> `sdkconfig` 在多个 build 目录之间共享，切换 target 前需要删除；`build.sh` 已自动处理。
> 每个变体使用独立 build 目录最省心。

---

## 首次使用

1. 上电，点阵屏显示 `--` 或传感器读数，设备开启热点 **Airnut-XXXX**（密码 `airnut1234`）。
2. 手机连接热点，浏览器打开 **http://192.168.4.1**。
3. 选择“连接 WiFi”，在扫描列表中选 2.4 GHz 路由器并输入密码；
   或选择“AP 直连模式”直接使用。
4. 连接成功后可用 `http://airnut.local` 或路由器分配的 IP 访问。
5. 在“设置 → Home Assistant · MQTT”中填写 Broker 地址、端口、用户名/密码，
   保存后 ESP32 会自动连接并发布 discovery。

热点名后缀来自 STA MAC 的后两字节，例如 `Airnut-8C1F`。
配置热点与 STA 同时工作时，热点通常保持在 192.168.4.1；可在设置中关闭。

### 接近与手势

- 手靠近任一红外窗口：面板点亮，HA `binary_sensor.有人接近` 变为 `on`。
- 左右挥手：切换页面（`left` / `right`）。
- 快速遮挡两侧：识别为 `tap`，翻到下一页。
- 最后一次动作超过“有人保持时间”（默认 30 秒）后，HA 恢复 `off`，面板熄屏。
- 这是**反射式接近检测**，不是测距雷达；检测距离取决于红外发射管、遮挡物反射率和环境光。
  灵敏度改变的是软件去抖时间，不改变发射功率。

---

## Home Assistant

### 配置

1. HA 安装并启用 **MQTT** 集成，连接到与空气果同一网络中的 Broker。
2. 打开空气果 Web UI → 设置 → MQTT，填写 Broker 地址（如 `192.168.1.10`）和端口 `1883`。
3. 保存后 5 秒内，HA 会出现设备 **空气果 1S / gen1**，实体自动创建。

### 实体

| 实体 | 类型 | 说明 |
| --- | --- | --- |
| 温度 | sensor | °C |
| 湿度 | sensor | % |
| CO2 | sensor | ppm |
| PM2.5 / PM10 | sensor | µg/m³（仅 1S 创建） |
| 电量 | sensor | % |
| WiFi 信号 | sensor | dBm |
| 有人接近 | binary_sensor | occupancy，自动发现 |
| 最近手势 | sensor | left / right / tap |
| 点阵亮度 | number | 0–15 滑条 |
| 接近唤醒 | switch | 开/关 |
| CO2 零点校准 / PM2.5 校准 | button | 见校准说明 |
| 重启设备 / 恢复出厂 | button | 危险操作 |

### MQTT 主题

设备 ID 取自 MAC 后 3 字节，例如 `airnut_a1b2c3`。

```
airnut/<id>/state           # 状态 JSON（retained）
airnut/<id>/availability    # online / offline（LWT）
airnut/<id>/prox            # ON / OFF（retained）
airnut/<id>/gesture         # left / right / tap（retained）
airnut/<id>/set/brightness  # 0..15
airnut/<id>/set/prox        # ON / OFF
airnut/<id>/set/page        # 0..4
airnut/<id>/btn/co2cal
airnut/<id>/btn/pmcal
airnut/<id>/btn/reboot
airnut/<id>/btn/factory
```

Discovery 前缀固定为 `homeassistant`，节点 ID 为 `airnut_<id>`。

---

## Web API

所有接口为同源 JSON，无鉴权，仅建议在可信局域网使用。

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/api/state` | 完整状态（设备、WiFi、MQTT、传感器、设置、运行时） |
| GET | `/api/scan` | 扫描 WiFi，返回 `aps[]`（阻塞 3–5 秒） |
| POST | `/api/wifi` | `{ssid, pass}`，连接并保存，最长等待 20 秒 |
| POST | `/api/settings` | 亮度、轮播、接近、手势、偏移等 |
| POST | `/api/calib` | `{type: "co2" \| "pm" \| "offsets"}` |
| POST | `/api/mode` | `{ap: true/false}` 开关配置热点 |
| POST | `/api/page` | `{page: 0..4}` |
| POST | `/api/mqtt` | `{enable, host, port, user?, pass?}` |
| POST | `/api/forget` | 清除 WiFi 并开启配置热点 |
| POST | `/api/reboot` | 400 ms 后重启 |
| POST | `/api/factory` | 清空 NVS（含 WiFi、MQTT、校准）后重启 |

---

## 传感器校准

### CO₂ 零点校准（S8）

- 把设备放在室外清新空气中静置 ≥ 5 分钟（约 400 ppm），再执行“CO₂ 零点校准”。
- 代码发送 Modbus `FE 06 00 00 00 00 + CRC`。**S8 不同固件版本使用的校准寄存器可能不同**，
  传感器可能不应答，此时返回失败属于正常现象。
- 更可靠的做法是使用 SenseAir 官方工具/寄存器表，按你的 S8 版本修改
  `sensorsCo2Zero()` 中的请求帧。

### PM2.5 基线（软件偏移）

- 在洁净环境中执行，把当前 PM2.5 读数记入 `pmOffset`，之后所有 PM 读数减去该值。
- 这是**软件零点修正**，不是激光颗粒物传感器的硬件校准。
- 可在设置中手动修改或清零。

### 温度 / 湿度偏移

- 与标准温度计/湿度计比对后填写偏移，范围分别为 ±10 °C、±30 %RH。
- 偏移在 `sensors.cpp` 读取后应用，会同时影响 Web、点阵和 MQTT。

---

## 引脚（建议方案，需按实物核对）

完整说明与注意事项见 **[docs/HARDWARE.md](docs/HARDWARE.md)**。下表是 ESP32 模组的 GPIO 编号，
不是空气果原排线的针脚号。

### gen1（STM32F103 + 74HC4514 + SC6617S）

| 功能 | GPIO | 方向/说明 |
| --- | --- | --- |
| 红外左 / 右 | 0 / 1 | 输入，上拉，低有效 |
| 电池 ADC | 2 | ADC，假设 2:1 分压 |
| I²C SDA / SCL | 3 / 4 | SHT3x/SHT2x |
| S8 TX / RX | 10 / 11 | UART1 9600 8N1 |
| 列时钟 / 数据 / 锁存 | 5 / 6 / 7 | SC6617S 串行假设 |
| 行 A0–A3 | 18 / 19 / 20 / 21 | 74HC4514 地址 |
| 行 LE / 使能 | 22 / 23 | LE 脉冲，EN 高电平消隐 |

### 1S（STM32F407 + HT1632C + S8 + PMS）

| 功能 | GPIO | 方向/说明 |
| --- | --- | --- |
| 红外左 / 右 | 0 / 1 | 输入，上拉，低有效 |
| 电池 ADC | 2 | ADC |
| I²C SDA / SCL | 3 / 4 | SHT3x/SHT2x |
| S8 TX / RX | 10 / 11 | UART1 |
| PMS TX / RX | 18 / 19 | UART0（IDF 中仅暴露 UART0/UART1；日志走 USB Serial/JTAG） |
| HT1632 CS1 / CS2 | 5 / 6 | 两片，各 8 行 |
| HT1632 WR / DATA | 7 / 8 | 3 线总线 |

> GPIO0、GPIO8 等在 C5/C6 上可能是启动 strapping 脚，外接电路请避免上电时强行拉低。
> 5 V 器件（点阵、风扇、S8 部分型号）必须电平转换/独立供电，不要直接接 3.3 V GPIO。

---

## 已知限制（务必阅读）

1. **从未上机验证**：没有在真实空气果上烧录、点亮或读取传感器。
2. **SC6617S 无公开数据手册**：gen1 的列驱动协议是根据拆机走线推断的 3 线移位寄存器；
   若点阵全暗、错位或乱码，需要示波器抓原主控时序并修改 `panel.cpp`。
3. **HT1632C 映射为假设**：1S 使用两片 HT1632C（0–7 行 / 8–15 行），
   地址步长 6 nibble/行、半字节位序可能不同，详见 `panel.cpp` 注释。
4. **S8 校准寄存器不确定**，CO₂ 读取本身是标准 Modbus 功能码 4，较可靠。
5. **电池分压比假设为 2:1**，请用万用表实测后修改 `battRead()`。
6. **1S 的风扇与 SD 卡未实现**：原板 SEPA 风扇、EMW3162 SDIO 和 microSD 未纳入 v0.2；
   需要额外 GPIO/驱动，欢迎提交 PR。
7. **没有 OTA、没有 Web 登录**：UI 与 API 仅适合可信内网。
8. **WiFi 频段**：ESP32-C6 仅支持 2.4 GHz；C5 支持 5 GHz，固件默认把 C5 国家码设为 `CN`
   以启用 5 GHz 信道（其他地区请修改 `wifi_mgr.cpp` 中的 `esp_wifi_set_country_code`）。
9. **红外不是测距**：接近判定基于反射触发沿 + 保持时间，不能用于精确距离或存在检测。
10. **编译未验证**：本仓库在无 ESP-IDF 工具链的环境中编写，未执行过 `idf.py build`；
    如遇编译错误，请附上完整日志提交 issue。

---

## 开发与贡献

- 代码使用 C++17 编写，避免 C++20 指定初始化器，以兼容 IDF 默认工具链。
- 新增机型：在 `board.cpp` 增加引脚表、在 `main/CMakeLists.txt` 选择后端、
  或扩展 `panel.cpp` 的 `#if AIRNUT_IS_1S` 分支。
- 提交前请至少完成 4 个变体的构建：

```bash
./build.sh
```

---

## License

MIT，见 [LICENSE](LICENSE)。

硬件资料、商标与原始固件归各自权利人所有；本项目仅用于个人设备修复与研究。
