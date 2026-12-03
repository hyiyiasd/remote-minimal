# remote-minimal

Windows 服务端和 Qt 客户端源码仓库。Android 手机端已独立到 [remote-minimal-android](https://github.com/hyiyiasd/remote-minimal-android)，安装包见手机仓库的 [Releases](https://github.com/hyiyiasd/remote-minimal-android/releases)。本仓库不再包含整个手机源码目录或构建缓存。

基于 Windows、C++17、Qt Widgets 和 IOCP 的远程控制项目。Qt 客户端管理设备、手动检测连接并显示远端 H.264 视频。服务端通过 IOCP 处理网络收发，将普通请求交给业务线程池，并为监控会话单独处理鼠标输入和视频。

UU 远程也收费了，一怒之下，干脆自己设计一个远程控制工具。从连接、文件传输到屏幕监控和鼠标控制，一步步把自己的远程工具做出来。

## 本机监控

1. 运行 `bin/ClientQt/ClientQt.exe`。Qt 自动在后台启动同目录或上一级目录的 `Server.exe`，在端口 9527 同时接受 IPv4 和 IPv6 连接，页面底部显示本机配对码。退出 Qt 时同时回收它启动的服务端。端口占用或启动失败会在页面显示。
2. 在左侧点击「本地电脑」，保存并选中 `127.0.0.1:9527`。点击下方「检测连接」。首次连接会显示证书确认框，请与目标电脑本机配对码输入框悬停提示中的 TLS 指纹核对后确认。远程使用时，目标电脑也可以打开 Qt，向控制端提供目标 IP、端口和页面显示的配对码。
3. 中间画面显示「可以连接」后，点击画面打开独立的监控控制窗口，输入目标电脑页面显示的配对码。标题栏的「设置」包含刷新率、分辨率和目标码率，标题栏同时显示实际画面尺寸和客户端实测解码帧率。

本机配对码首次启动时随机生成，保存在当前 Windows 用户的 `HKCU/Software/RemoteMinimal/Server/PairingToken`，后续启动复用。点击「刷新配对码」后保存并立即启用新码，旧码无法建立新的监控或提交电源请求，已经建立的监控继续运行。可选中配对码复制。独立运行 `bin/Server.exe [端口] [监听 IPv4 或 IPv6 地址]` 时也使用同一配对码，并可按 Ctrl+C 停止。

Qt 客户端也可通过「添加设备」保存其他电脑的名称、IP 地址或域名，以及端口。每次启动设备状态恢复为「未检测」，点击「检测连接」才发起一次检查。设备地址保存在本机，检测结果只在本次运行有效，远端配对码首次验证成功后由 Windows DPAPI 加密保存，后续自动提交验证，失效后才重新输入。编辑设备可主动忘记配对码。

「文件传输」可浏览远端磁盘和目录、下载文件。「重启」和「关机」会显示目标设备并确认操作，自动使用已成功保存的配对码，确认后由服务端提交带 30 秒倒计时的 Windows 电源请求。程序不会要求 Windows 强制关闭应用。电源命令和刷新率调节需要同时更新客户端和服务端。

## 工程结构

| 路径 | 功能 |
| --- | --- |
| `Client/ClientQt` | Qt Widgets 客户端、设备存储、手动检测及视频界面 |
| `Client/WatchSession.*` | 控制与视频长连接、输入队列、H.264 后台解码 |
| `Client/CheckConnection.*` | 控制台连接检查及普通短连接验证 |
| `Server/EdoyunServer.*` | IOCP 接入、拆包与异步发送 |
| `Server/WatchServer.*` | 监控配对、顺序执行鼠标输入、持续发送视频 |
| `Server/DesktopCapture.*` | 主屏采集和 NV12 转换 |
| `Server/Command.*` | 普通命令及业务回包 |
| `Common/Packet.h`、`Common/WatchProtocol.h` | 基本包格式及监控消息 |
| `Common/H264Codec.*` | Media Foundation H.264 编解码 |

## 传输方式

普通请求使用短连接，业务响应由 `End` 结束。连接检查使用命令 `1981`。Qt 文件界面使用现有的盘符、目录和下载命令。电源请求在服务端验证配对码后执行。

监控使用两条连接到同一端口的 TCP 长连接。一条按序处理鼠标输入，另一条持续接收 H.264 视频。主屏优先使用 DXGI 采集，初始化条件不足时使用 GDI。客户端后台解码后，只保留最新的画面供 Qt 窗口绘制。

分辨率可选 720p、1080p、2K（2560×1440）。采集等比缩放，输出不会超过远端桌面的实际尺寸。720p 和 1080p 可选 30、60、90、120 Hz，2K 在当前 H.264 解码兼容范围内提供 30、60 Hz。设置值是推送上限，实际帧率取决于桌面、采集、编解码和网络。

目标码率默认「自动（适应网络）」，也可以手动输入 1–50 Mbps。自动模式以分辨率和帧率对应的推荐值为上限，从较低码率起步。客户端定期反馈已接收的视频帧，服务端发现视频积压或反馈延迟增大时降低编码目标，连续稳定后逐步恢复。菜单显示当前编码目标，实际流量随画面变化。手动模式按所填目标编码，不根据反馈调节。

Qt 客户端接受 IPv4、IPv6 和域名；控制台客户端保留 IP 地址输入。IOCP 服务端默认绑定 `[::]:9527`，在绑定前设置 `IPV6_V6ONLY=0`，同一个 IPv6 套接字同时接受 IPv6 和 IPv4 映射连接。AcceptEx 的接入套接字沿用监听地址族，地址缓冲区按 sockaddr_storage 分配，实际地址长度按对应地址族传入。

监听套接字同时启用 `SO_EXCLUSIVEADDRUSE`，端口被占用时会报告启动失败，避免双栈与已有的 IPv4 监听重叠。

本机可添加 `127.0.0.1` 或 `::1`，端口单独填写 9527，再点击「检测连接」。证书指纹按地址和端口分别保存，所以首次使用另一个地址时也会要求确认。局域网链路本地 IPv6 地址使用 `fe80::…%接口编号`，Qt 输入时也可以使用可识别的本机接口名。服务端显式绑定链路本地 IPv6 时使用数字接口编号。

独立启动时，`bin/Server.exe 9527` 默认双栈监听；`bin/Server.exe 9527 127.0.0.1` 仅绑定 IPv4 本机回环；`bin/Server.exe 9527 ::1` 仅绑定 IPv6 本机回环；`bin/Server.exe 9527 0.0.0.0` 监听所有 IPv4 接口。公网 IPv6 直连还取决于两端路由与电脑、路由器的防火墙规则。当前尚未接入打洞或中继。

监控、电源及全部文件命令需要配对码。服务端拒绝旧的未鉴权文件请求，不能回退到旧协议。仅连接检测命令 1981 可匿名使用。此项目仍需结合主机防火墙和最小 Windows 运行权限部署，不能把鉴权视为完整安全审计。

## 传输加密

检测、文件、控制与视频连接统一使用 TLS。服务端使用 Windows Schannel，当前启用 TLS 1.2 与系统强加密策略，通过内存 TLS 状态机处理握手、半包、解密和分片加密，套接字收发继续交给 IOCP。Qt 客户端使用 QSslSocket，要求 TLS 1.2 或以上。明文客户端会被拒绝，两端需要一起升级。

服务端首次启动在当前 Windows 用户的个人证书库生成持久化的自签名 RSA 证书，私钥由 Windows 密钥容器管理。鼠标悬停在 Qt 本机配对码输入框上可查看 SHA-256 指纹。首次检测时用户核对并确认指纹，证书指纹按目标地址和端口保存在 `HKCU/Software/RemoteMinimal/TlsPins`。后续所有连接，包括后台监控与文件请求，必须匹配已确认的证书。证书改变、缺失或过期会拒绝连接。确认设备因重装等原因更换证书后，可删除该注册表键下对应 `IP:端口` 的旧值，再重新检测并核对新指纹。

首次信任依赖用户通过可信方式核对目标指纹。配对码用于控制会话授权，证书用于确认目标和加密传输。刷新配对码继续沿用当前 TLS 证书。控制台客户端也使用 TLS，首次使用前须先通过 Qt 检测并确认该地址的证书。

TLS 保护传输机密性和完整性，文件访问权限仍由现有业务代码与服务端 Windows 用户权限决定。Qt 发布目录需要包含 `tls/qschannelbackend.dll`，可用 windeployqt 收集插件。

## 构建

服务端和控制台客户端使用 Visual Studio 2026 的 C++ 桌面工具、MSVC v145 和 Windows SDK。打开 `RemoteMinimal.slnx`，选择 `Release | x64` 构建，或在仓库根目录运行下列命令生成 `bin/Server.exe` 和 `bin/Client.exe`。

```powershell
.\build.ps1
```

Qt 客户端需要 Qt 6.5 或更新的 Windows 套件，编译器需和 Qt 套件匹配。在 Qt Creator 中打开 `Client/ClientQt/CMakeLists.txt` 即可构建。命令行以本机的 Qt MinGW 套件为例，先把 Qt 和对应 MinGW 的 `bin` 目录加入 `PATH`：

```powershell
cmake -S Client/ClientQt -B obj/ClientQt-mingw -G "MinGW Makefiles" -DCMAKE_PREFIX_PATH=D:/Qt/6.11.1/mingw_64 -DCMAKE_BUILD_TYPE=Release
cmake --build obj/ClientQt-mingw --parallel
```


## 阿里云 IPv6 DDNS 和配对码记忆

电脑端左侧新增「阿里云 DDNS 设置」。填写阿里云管理的主域名（如 example.com）、主机记录（如 pc，根域名为 @）、RAM 子账号 AccessKey ID 和 Secret，保存并启用。Secret 留空保留旧值，可选择清除 AccessKey 并停用。AccessKey 由 Windows DPAPI 加密保存在当前用户注册表，不写入设备配置或日志。Qt 和 APK 的设备地址可填写 pc.example.com，端口仍为 9527。首次通过域名连接需单独检测并核对 TLS 证书。

AliDdns 每 60 秒检查 IPv6，自动选择当前 IPv6 出口的可用公网地址，优先非临时地址，也可手动指定网卡。地址改变时通过 HTTPS 调用阿里云 RPC；先查询默认线路 AAAA，再按需创建或更新。新记录 TTL 为 600 秒，DNS 缓存会导致短暂延迟。地址不变时每 15 分钟核对云端记录；失败按 60、120、240、480、900 秒退避。多条默认线路 AAAA、禁用记录和无效响应均报错，不擅自删除记录。DDNS 随 Qt 启动并在退出时停止，不提供打洞或中继。

RAM 权限只需目标域名的 alidns:DescribeSubDomainRecords、alidns:AddDomainRecord、alidns:UpdateDomainRecord。请按阿里云控制台当前资源授权规则限制到目标域名，不使用主账号全权限密钥。真实阿里云解析更新需配置用户自己的域名和 AccessKey；本地回归未修改真实 DNS。

普通文件请求统一改为授权封装：命令 120 = 16 字节当前配对码 + 2 字节小端内部命令 + 原始请求体。服务端在进入列盘符、列目录、下载、删除或打开文件的处理函数前校验配对码。裸文件命令 1、2、3、4、9 一律返回 1326。命令 121 仅验证配对码，不占用监控会话，也不触发电源或文件操作。响应使用原内部命令号，错误 1326 与文件权限错误 5 分开。

Qt 使用 Windows DPAPI，Android 使用 Keystore AES-GCM 加密保存最后成功验证的配对码，并绑定目标地址、端口和证书指纹。每次操作自动提交验证，不依赖本机缓存决定是否放行。刷新后旧配对码不能通过新的请求；已经建立的监控继续沿用原会话，进行中的文件请求不强制中断。网络错误和普通文件权限不足不清空凭据。关机和重启继续要求操作确认。

### 验证

完整协议回归需要 PowerShell 7，并将手机端独立仓库克隆为同级的 `remote-minimal-android`，或通过 `-AndroidSource` 指定其目录。运行 `build.ps1` 构建服务端后可执行：

```powershell
./tests/Verify-DdnsAuth.ps1 -AndroidSource ../remote-minimal-android
```

构建 Qt 时设置 REMOTE_MINIMAL_BUILD_CHECKS=ON，生成 CoreChecks。运行 tests/Verify-DdnsAuth.ps1，并让运行环境能加载 Qt DLL 与 offscreen 平台插件。测试绑定回环地址，使用临时文件，临时刷新测试服务端配对码后恢复原注册表值；不执行真实重启、关机或打开现有程序。覆盖 IPv4/IPv6 的旧请求与错误码拒绝、1 MiB 下载完整性、临时文件删除、缺失文件打开请求、配对码刷新、Java H.264 接收、Qt 自动复用和失效重输、DPAPI 及 RPC 签名对照。真实阿里云账户更新与 Android 真机触控仍待用户配置和设备验证。
