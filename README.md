[简体中文](README.md) | [English](README_EN.md)

# 一键播放 AutoPlay

**看片、听歌、看图，可以实用，可以专业。**

> **现已发布至MicroSoft Store免费下载；Steam将在近期上架也是完全免费~**

[发布与下载](../../releases) · [AutoCard](https://github.com/hehedi/AutoCard) · [AutoLibrary](https://github.com/hehedi/AutoLibrary) · [关联软件](#related-apps) · [图文介绍](https://www.bilibili.com/opus/1261109162464509972) · [授权条款](LICENSE)

免费 ·  Windows / Linux / macOS / [Mobile](https://github.com/hehedi/AutoPlay-Mobile) · 多语言

AutoPlay 是一款跨平台专业播放器。除了常见音视频与图片，也能直接打开多种电影摄影机原片、专业图像序列、相机 RAW、Live Photo 和 PSD 文件，内置 HDR 映射、LUT 预览、逐帧定位、A/B 对比与音画波形图表等专业功能，全平台功能统一。

提供开放API供开放各类插件，软件内也自带插件供参考使用：[查看API开放手册](https://github.com/hehedi/AutoPlay-Plugins)

可独立安装运行，也可搭配 AutoCard 导卡流程、AutoLibrary 资产库使用。

AutoCard、AutoPlay、AutoLibrary不会收集你的任何信息，全部数据都在本地运行，软件本身不会联网

![AutoPlay 主界面](docs/autoplay-main.png)

## 请注意

· "插件库"中会带有"在线元数据"插件，此插件会联网访问目标平台搜集相应信息，具体请查看此插件关于页面
如不想使用此插件，可在安装后在播放器设置中的插件页面中删除此插件，或是不安装插件库

· "诊断日志"会收集你终端的基础信息，具体在软件设置中的诊断日志查看详情，请放心此设置默认是关闭的

## 核心功能

| 功能 | 说明 |
| --- | --- |
| **专业素材回放** | 原生适配 MXF、ProRes、BRAW、R3D、ProRes RAW、ARRIRAW / ARRICORE 与图像序列。 |
| **图片、RAW 与图层** | 打开常见图片、HEIF、JPEG XL、Live Photo、相机 RAW 及带 Alpha 通道的素材；支持播放器内分图层查看 PSD 与序列帧。 |
| **HDR、直通与 LUT** | 适配 HDR10、HDR10+、HLG 与 Dolby Vision（MEL / FEL），可做 SDR 亮度映射或显示器原生独占直通；可加载自定义 LUT。 |
| **音乐与音频链路** | 引擎支持 I/O 隔离、WASAPI 独占、ASIO 与 DSD 输出，完整显示当前输出链路；内置歌词增强，提供更好的本地歌词体验。 |
| **精确审阅** | 逐帧审阅、SMPTE 时间码、AB 点循环；提供原画、降分辨率回放档位，提示读取、解码或呈现环节的掉帧。 |
| **A/B 画面对比** | 并排、滑动分割或叠加差异图；载入参考图或对比视频，单独调整时间轴对齐后同步播放或逐帧核对。 |
| **画面与声音分析** | 亮度波形、RGB 直方图、白平衡辅助，以及分声道音频波形与频谱。 |
| **截图、录制与标注** | 保存无损当前帧、对比图、波形图或指定出入点的视频片段；在画面上加文字、箭头、框线与马赛克。 |
| **外设、投射与桌面** | 读取光驱（含光盘菜单）、采集卡与摄像头；支持 NDI、DLNA 与浏览器网页接收的局域网投射，提供资源管理器缩略图支持。 |

**其他详细介绍请移步至Microsoft Store或Steam(尚未发表)**

## 与 AutoCard、AutoLibrary 协作

| 软件 | 适合的工作 |
| --- | --- |
| **一键播放 AutoPlay** | 打开媒体、日常影音播放、图片/图层查看与专业素材审阅；可独立使用。 |
| **[一键导卡 AutoCard](https://github.com/hehedi/AutoCard)** | 拍摄团队 DIT 拷卡工具。自动识别机型，按项目、日期、机位与卡号归档，多目标盘同步复制、校验并生成导卡报告；共用 AutoPlay 审阅内核（支持按住空格快速预览），剪辑前可批量转码生成代理文件。 |
| **[媒体资产库 AutoLibrary](https://github.com/hehedi/AutoLibrary)** | 本地媒体资产库，统一管理视频、照片与音乐，支持分类检索、照片墙、专辑/艺术家联动及 TV 大屏幕模式。配套轻量服务端支持 Docker 部署与多端访问，采用原始音视频流传输并由播放端本地硬件无损解码，授权后支持跨客户端远程播控。 |

两款组件同样免费。AutoLibrary 客户端依赖 AutoPlay；资料库的组织、索引与资料管理由 AutoLibrary 提供。安装 AutoPlay 无需同时安装 AutoCard。

## 下载与安装

1. 在 [Releases](../../releases) 下载对应平台的版本，查看该版本的功能与兼容性说明。
2. Windows 安装包中的 `Setup.exe` 与 `Setup-1.bin` 文件须来自同一发布批次，放在同一位置后运行安装程序。
3. 安装时默认勾选全部组件，也可按需求只选专业解码、音频、缩略图、投射及扩展组件。
4. 安装后即可打开媒体文件，音频输出设备、默认打开方式与个人偏好可在设置中调整。

**软件和功能组件均免费。** 用不到的可选组件除了在安装时取消勾选，后续也可在软件“关于”界面中删除以减少硬盘占用，需要时再补装

**另外注意**
Windows 的 HDR 显示、独占直通、WASAPI / ASIO、资源管理器缩略图等功能依赖相应平台与组件，其他平台请以对应发布包说明为准。

高分辨率、高帧率和 RAW 回放性能受 CPU、GPU、驱动、存储速度及图表处理负载影响。原画与降低分辨率档位提供不同的回放选择，不承诺任意设备均可满帧播放。

图表、差异图和显示调整用于辅助审阅，不能单独证明显示器已完成物理校准。各格式可用的高级处理功能以当前回放路线为准。

</details>

## 项目缘起

AutoPlay 最初只是 AutoCard 素材浏览器里的一个快速预览窗口，后来随着拍摄工作与日常影音需求逐步发展为独立播放器。它的出发点一直很直接：让拍摄时常用的审阅工具，也能在日常看片、听歌和看图时顺手使用。

[早期开发记录与图文展示 →](https://www.bilibili.com/opus/1261109162464509972)

## 语言与许可

内置多语言；另外也可将语言文件放入软件的 `language` 文件夹，扩展其他语言。

本软件**免费使用，采用专有授权，不公开源代码**。使用与分发限制请参阅 [`LICENSE`](LICENSE)。第三方组件的许可声明见软件“关于”页面及随附许可文件。

Copyright © 2026 **hehedi**. All Rights Reserved.
