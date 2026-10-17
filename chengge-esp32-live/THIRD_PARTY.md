# 第三方组件与授权边界

本清单记录此开发固件的构建依赖，不构成法务结论、平台授权或整套系统的商业许可。项目自身代码没有在此擅自授予新开源许可；对外分发/商用需另行确认权利与各第三方条款。

## 依赖来源与锁定

| 组件 | 实际构建版本 / 来源 | 许可记录 |
|---|---|---|
| ESP-IDF | v6.1；commit `fff9895c82d744c7237be8847347bdd1b07c6643`，Espressif 官方 SDK | 根 Apache-2.0；组件内可能有额外条款/NOTICE，不能将全部二进制笼统视为 Apache |
| espressif/esp_websocket_client | 1.8.0；官方组件注册表，锁定见 dependencies.lock | Apache-2.0 |
| espressif/cjson | 1.7.19~2；官方组件注册表，锁定见 dependencies.lock | MIT |
| miniz | 3.1.0 源码片段，richgel999/miniz；通过项目适配器编译未修改的 miniz_tinfl.c（私有符号前缀避免 ESP32 ROM 同名 ABI 冲突） | MIT，原版权见 third_party/miniz/LICENSE |
| Noto Sans CJK SC Regular 位图字库 | notofonts/noto-cjk 官方字体转换；21392 个 16×16 字形，来源及哈希见 main/font16.json | SIL Open Font License 1.1；文本见 docs/licenses/NOTO-CJK-OFL.txt |
| esptool | 实际构建工具5.4.0；不嵌入 firmware 或源码 ZIP | 安装依赖时另按其许可使用 |

组件注册表地址为 `https://components.espressif.com/`，SDK 项目来源 `https://github.com/espressif/esp-idf`，miniz 项目来源 `https://github.com/richgel999/miniz`。这些是来源定位，不表示抖音认可接口或可商业采集。

锁定哈希：

- esp_websocket_client: `dc00233af846f3a744ada283a300e0d586040aadc3ee67361645ecdce4523672`
- cjson: `e788323270d90738662d66fffa910bfe1fba019bba087f01557e70c40485b469`
- 已复制 miniz 文件与许可的 SHA-256 见 `docs/依赖文件校验.txt`，便于定位这一份源码；不是独立供应链审计。

## 许可文本

源码包内保留：

- `docs/licenses/ESP-IDF-APACHE-2.0.txt`
- `docs/licenses/ESP-WEBSOCKET-APACHE-2.0.txt`
- `docs/licenses/CJSON-MIT.txt`
- `docs/licenses/esp-idf-components/`：按本次构建组件列表收集的 LICENSE/COPYING/NOTICE 文件。
- `third_party/miniz/LICENSE`
- `docs/licenses/NOTO-CJK-OFL.txt` 和 `docs/licenses/NOTO-CJK-NOTICE.txt`（原字体版权及许可声明）

固件包将这些文本放在 `licenses/`，另附 `MINIZ-MIT.txt`。ESP-IDF 还可能包含预编译库、组件源码内行级许可或其他分发要求；所收集文件**不等于完整商业合规审计**。正式分发需核对具体链接库、源码义务、商标、出口及其他适用限制。未重新许可第三方文件。

## 没有引入的内容

- 没有从原 Mac 工程复制 DeepSeek 密钥、`.local`、会话/Cookie、数据库、运行日志或虚拟环境。
- 没有复制来源不明或商业使用权未确认的抖音签名脚本。
- 没有将依赖 Python/Node/V8 的签名服务假称板上实现；也不把远程签名服务藏在固件中。
- `main/signer.cpp` 已实现原生实验签名；不是浏览器/Node/V8 或远程代签。功能性分析参考了 DouyinLiveWebFetcher 固定版本，未将其 JS 源码放入项目或分发包。此过程不是已证明的 clean-room 开发，也不构成权利或平台授权确认；来源和未解决的许可问题见 `docs/原生签名说明.md`。真实生产采集尚未完成。

## 使用边界

抖音网页协议不等同于官方稳定接口。即使离线解码测试或连接在其他环境中成功，也不能推导平台授权、全量性或持续商业可用。应使用经许可的接口与自己的受控测试场景，遵守平台条件及隐私要求，不绕过访问限制或把技术研究当作商业授权。

可选 DeepSeek 调用需要用户自己的云端账号/API 权限；AI与TTS提供商各自有条款、费用和数据处理要求。本开发版已集成用户显式启用的可选Azure Speech TTS，但未调用付费服务，实际合成和可听播放仍需验收。

## 屏幕与字库来源

屏幕接线按原板硬件身份与 `78/xiaozhi-esp32` 的星智 1.54 寸配置交叉核对；来源路径为 `main/boards/nologo/xingzhi-cube-1.54tft-wifi/config.h` 和同目录板级文件。新驱动独立使用 ESP-IDF esp_lcd API，没有复制原项目显示实现。来源定位不是所有 N16R8 板的通用接线保证。

字库来源为 `https://github.com/notofonts/noto-cjk` 中 `Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf`。项目只交付转换后的 `main/font16.bin`、元数据及转换工具，不包含完整 OTF。字库转换需另行安装 Pillow 12.3.0；Pillow 不嵌入固件或源码包。保留原版权及 OFL 文本，衍生位图受该字体许可约束。


## 乐鑫 ESP-TTS（本地中文语音）

采用官方 `espressif/esp-sr` 固定提交 `c8665147ccf6409c7752ea096d37c1af81666196` 的 ESP32-S3 中文TTS引擎、外部声音模板、语音数据和头文件。文件保存在 `third_party/esp_tts/`，来源与SHA-256见 `manifest.json`；库与模型下载时另与该提交Git blob SHA-1比对。使用外部数据模板，不链接内置整套声音。

许可为供应商 **ESPRESSIF MIT License**，限用于乐鑫产品，必须保留版权及完整许可；文本见 `third_party/esp_tts/LICENSE`，固件包保留 `licenses/ESP-TTS-LICENSE.txt`。未重新许可供应商预编译库；本项目采用ESP32-S3满足其硬件用途限制。这不是商业合规审计。
