# remote-minimal

基于 Windows、C++17、MFC 和 IOCP 的远程控制项目，参照原有 `new project` 工程逐步重建。客户端通过界面提交请求，服务端通过 IOCP 处理收发，并将完整请求交给业务线程池执行。

## 项目缘起

UU 远程也收费了，一怒之下，干脆自己设计一个远程控制工具。从连接、文件传输到屏幕监控和鼠标控制，一步步把自己的远程工具做出来。

## 当前功能

| 命令号 | 功能 | 业务响应内容 |
| --- | --- | --- |
| 1981 | 连接检查 | 空数据区确认包 |
| 1 | 获取盘符 | 盘符字符串 |
| 2 | 获取目录内容 | 文件或目录标记及名称，每个条目一个包 |
| 3 | 打开远程文件或程序 | 空数据区确认包 |
| 4 | 下载文件 | 文件长度首包及文件内容分块 |
| 5 | 远程鼠标操作 | 空数据区确认包 |
| 6 | 获取主屏幕截图 | PNG 图像字节 |
| 7 | 显示锁屏窗口 | 空数据区确认包 |
| 8 | 退出锁屏窗口并恢复桌面状态 | 空数据区确认包 |
| 9 | 删除远程文件 | 空数据区确认包 |

服务端执行出错时返回 Error 包，响应结束时追加 End 包。两端使用 `CPacket::Data()` 序列化，使用 `CPacket::Parse()` 处理 TCP 字节流中的半包和粘包。

## 工程结构

```text
remote-minimal/
├─ RemoteMinimal.slnx            Visual Studio 解决方案
├─ Client/
│  ├─ Client.vcxproj             控制台连接检查客户端
│  ├─ main.cpp
│  ├─ CheckConnection.h/.cpp     控制台连接检查及同步收发
│  └─ ClientMfc/
│     ├─ ClientMfc.vcxproj       MFC 图形客户端
│     ├─ ClientController.*     持有主窗口，转发命令及地址设置
│     ├─ ClientSocket.*         请求队列、后台网络线程、窗口结果通知
│     ├─ ClientMfcDlg.*         连接检查和文件浏览界面
│     └─ CWatchDialog.*         截图显示、鼠标操作、锁屏及解锁入口
├─ Server/
│  ├─ Server.vcxproj
│  ├─ main.cpp                  服务启动和停止入口
│  ├─ EdoyunServer.*            IOCP、连接上下文、异步接收及发送队列
│  ├─ EdoyunThread.*            业务线程池
│  ├─ Command.*                 各命令的具体处理和业务回包
│  └─ LockDialog.*              锁屏窗口
├─ Common/
│  ├─ Packet.h                  协议包和鼠标数据序列化
│  └─ WinUtil.h                 Windows 资源与字符串辅助代码
└─ build.ps1                    构建服务端和控制台客户端
```

## 请求处理流程

1. 窗口读取输入，经控制器把请求提交给 `CClientSocket`。请求保存目标窗口、请求编号、地址快照和命令包。
2. 客户端后台线程逐个执行队列请求，建立 TCP 连接，发送命令并接收响应。
3. 服务端 IOCP 工作者处理完成通知，`Complete()` 累计字节并解析完整请求。
4. 业务线程池执行服务端 `Process()`，由 `CCommand::ExcuteCommand()` 按命令号分发。
5. 业务函数通过 `reply()` 回调将响应交给连接发送队列，底层投递 `WSASend()`。发送完成后，IOCP 的 `Complete()` 推进续发和回收。
6. 客户端解析响应，通过 `PostMessageW()` 将结果交给登记的窗口，由窗口线程更新界面。

## 当前屏幕监控流程

当前采用定时请求 PNG 截图的方式。监控窗口设置约 200ms 的定时器，并用 `pending_` 控制在途截图请求。上一请求收到 Done 后，后续定时器消息才提交下一次命令 6。

```text
客户端提交命令 6
    → 服务端业务线程执行 SendScreen()
    → GetDC 获取主屏幕绘图上下文
    → BitBlt 将屏幕像素复制到 CImage
    → CImage::Save 将图像编码为 PNG，写入内存流
    → PNG 字节装入命令 6 业务包，随后发送 End
    → 客户端 Process 接收，CPacket::Parse 解析协议包
    → Notify 把图像包交给监控窗口
    → OnSendPackAck 调用 Bytes2Image
    → CImage::Load 从内存流解码 PNG
    → Invalidate 请求重绘，OnPaint 用 StretchBlt 绘制图像
```

图像在内存中编码和解码。一张 PNG 对应一个业务包，TCP 收发可以分多次完成。实际更新速度受截图、编码、传输和解码耗时影响。
鼠标采用独立的命令 5，将显示坐标换算成远程主屏幕坐标，由服务端的 `SetCursorPos()`、`SendInput()` 执行。操作效果通过后续截图更新。

## 后续优化计划

### 视频编码与持续传输

计划将逐张 PNG 截图升级为视频编码流，利用连续帧之间的关联降低传输开销，改善画面连续性和操作反馈延迟。
后续实现包括持续采集与编码、视频开始与停止请求、码流参数和帧时间戳传输、客户端持续解码与显示，以及排队和延迟控制。
视频接收与普通控制命令需要分别推进，使鼠标操作能够在持续接收视频期间执行。具体编码器与传输协议在实现时评估。

### IPv6 两台电脑直连

当前源码使用 IPv4 地址结构和控件。计划增加 IPv6 地址输入、解析、监听和连接能力，让两台具备可达 IPv6 地址的电脑直接建立 TCP 连接。
后续实现包括调整地址表示与输入控件，适配客户端连接、服务端监听及 AcceptEx 地址缓冲区，并在路由和防火墙允许目标端口访问的环境中验证跨电脑连接、文件传输和屏幕监控。

视频编码流和 IPv6 直连均为后续计划。

## 开发环境与构建

当前工程使用 Windows、Visual Studio 2026、MSVC v145 工具集、Windows SDK、C++17 和 MFC。安装 C++ 桌面开发及匹配工具集的 MFC 组件，打开 `RemoteMinimal.slnx`，选择 `Debug` 或 `Release`、`x64`，生成解决方案。
解决方案包含 `Server`、控制台 `Client` 和图形界面 `ClientMfc`。运行图形客户端时，将 `ClientMfc` 设为启动项目，并先在目标电脑启动服务端。

也可在仓库根目录执行以下命令，构建服务端及控制台客户端。

```powershell
.\build.ps1
```

输出为 `bin\Server.exe` 与 `bin\Client.exe`。MFC 图形客户端通过 Visual Studio 中的 `ClientMfc` 项目构建。
服务端默认端口为 9527，也可通过位置参数指定端口。

```powershell
.\bin\Server.exe 9527
```

在另一终端执行控制台连接检查，或在 MFC 客户端填写目标电脑 IPv4 地址及相同端口。

```powershell
.\bin\Client.exe 127.0.0.1 9527
```

服务端通过 Ctrl+C 停止。首次验证可使用本机地址 `127.0.0.1`。
