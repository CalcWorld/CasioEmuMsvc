# 原生前端协议 v1

## 机型与实例

默认入口为 http://127.0.0.1:8796/ 。以下 id 为机型目录对应的不透明字符串，客户端应从列表读取，不能转成 JS Number。每个目录同一时间最多有一个实例。不同目录的实例可以并行运行。

| HTTP 请求 | 作用 |
| --- | --- |
| GET `/api/models` | 返回 models 数组与预启动机型 selected。每项含 id、name、folder、width、height、source、hardware、board、real、state |
| POST `/api/instances/{id}` | 启动或复用实例。第一帧就绪后返回 204，找不到机型返回 404，启动未成功返回 503 |
| DELETE `/api/instances/{id}` | 通知对应原生进程退出。客户端通过列表状态确认停止 |
| GET `/panel?id={id}` | 返回当前机型的面板资源，SVG、PNG 或 BMP 等 |

列表状态有 off、starting、running、closing。页面 `/emu/?id={id}` 与 `/debugger/?id={id}` 连接相同实例。传入命令行 model 时，访问 /panel 和 /ws 可省略 id 以选择该机型。

## WebSocket 数据

实例启动后连接同源 `/ws?id={id}`。每条二进制 WebSocket 消息为一个完整的 MessagePack 数组。服务端先发送机型描述，再推送最新完整帧。客户端可以忽略数组末尾新增字段。

```text
["model",1,name,source,face,keys,width,height,pitch,pixel,icons,board,defs,ink,features]
["frame",seq,paused,pixels,status,held,resetId,revision]
```

- 矩形格式为 [x,y,w,h]。source、face 分别是面板图源矩形和逻辑目标矩形。keys 中每项为 [kiko,keyname,rect,shape]，shape 为空时回退到矩形，否则用 SVG 几何轮廓和共享 defs。坐标相对于逻辑面板。
- width 和 height 是导出的点阵尺寸。board 为 true 时 pixel 代表 LCD 整体目标矩形。传统机型中 pixel 为首个像素矩形，步距由 pitch 的 w 和 h 给出。纯段码机型可以没有点阵。ink 是 RGB 墨色。
- icons 中每项为 [src,dest,svg,name] 或 null。优先使用独立 SVG，缺失时从面板图按 src 裁剪，均绘于 dest。
- pixels 为行优先的亮度字节，status 对应 icons 数组，均为 bin，每点 0 至 255，0 为透明。held 为原生端当前施加的按键码，resetId 在显式复位时递增。
- revision 为实例级调试版本，旧服务缺少该字段时按 0 处理。执行控制、调试写入、断点配置及核心停止会使版本递增并触发帧。可以合并中间帧，收到新版本时重新获取当前页数据。命中记录由核心保留。
- LCD 和状态栏按 60 Hz 采样，按键、复位和调试版本变化时提前采样。画面无变化且无输入或调试事件时不发送。暂停后允许 500 ms 的屏幕响应时间。慢连接允许跳帧，重连后用新的机型描述和完整帧恢复。

| 客户端消息 | 作用 |
| --- | --- |
| `["key",kiko,true]` / `["key",kiko,false]` | 按下或释放一个无符号字节键码。仅第一次按下和最后一个来源释放会改变核心按键状态 |
| `["release"]` | 释放本连接全部按键。断开时自动执行 |
| `["pause",true]` / `["pause",false]` | 暂停或继续，以帧内的 paused 确认状态 |
| `["reset"]` | 释放全部按键并复位芯片组，保留暂停状态 |

每条客户端命令最多 128 字节。上述控制操作通过显示帧确认。调试操作使用独立的请求和响应。

## 调试数据订阅

机型描述末尾的 features.subscriptions 为 true 时支持下列消息。原有 debug 请求和应答仍可单独使用。

```text
["subscribe",slot,generation,hz,name,...args]
["unsubscribe",slot]
["update",slot,generation,revision,error,data]
```

- slot 为每条连接独立的 0–15 整数。同一 slot 再次订阅会覆盖原范围。generation 是客户端分配的 uint32，每次换区或复用 slot 时更新。客户端丢弃不匹配的迟到包。revision 与显示帧使用同一个调试版本号，多次常规采样可以有相同的 revision。
- hz 为 1–60 的整数。订阅后立即返回完整快照，其后仅在数据变化时发送完整快照。error 成功时为空字符串。工具不支持或范围无效时返回 invalid 和 null，并移除该订阅。消息结构错误、slot 或频率越界会断开连接。
- 在 CPU 批次之间采样。同一轮相同查询共享结果。暂停时停止周期采样，调试版本变化时立即复核。ROM 仅在订阅、换区和调试版本变化时复核。实际频率受核心执行批次和数据变化影响。
- 慢连接按 slot 合并待发快照，调试命令的独立应答不参与合并。取消订阅不撤回已经在途的消息。断开时回收连接的订阅，SDK 重连成功后重订仍有效的范围。浏览器隐藏或切走调试页时取消对应订阅。

| name | args | data | 网页默认 Hz |
| --- | --- | --- | --- |
| cpu | 无 | architecture、paused、registers，格式见 CPU 调试 | 30 |
| position | 无 | pc，按机型附加 lr | 30 |
| memory | 空间名、显示地址、单元数 1–4096 | data 二进制，按机型附加 sp 和 cursor。PC、LR 单独订阅 position，避免重复发送未变化的内存 | 30 |
| watch | 无 | 同 watch 工具，含调用栈 | 15 |
| points | 无 | 同 points 工具。命中计数变化后按需读取 hits | 30 |
| locks | 无 | 同 locks 工具 | 30 |
| trace | 起始行号 | 同 trace 工具，仅 ePS | 10 |

```ts
const stop = client.subscribe('memory', 30, ['Ram', 0x9000, 1024],
  snapshot => drawBytes(snapshot.data))
stop() // 离开内存页时调用
```

## CPU 调试

每个连接自行分配 32 位无符号请求编号 rid，同一连接上尚未完成的请求使用不同编号。服务端限制每个连接最多 32 条未完成请求，超限或消息结构错误将断开连接。

```text
["debug",rid,"read"]
["debug",rid,"step"]
["debug",rid,"write",name,value]

["debug",rid,error,paused,architecture,registers]
```

前三行为请求，最后一行为响应。模拟线程按顺序执行命令并返回操作后的完整快照。响应只发到请求连接，独立排队，不参与显示帧合并。其他调试器可通过 read 获取新状态。SDK 对应接口为 `client.debug('read')`、`client.debug('step')` 和 `client.debug('write','R0',0x2a)`，返回 Promise。连接中断或 5 秒超时后请求失败，不自动重放写入或单步命令。

- error 为空字符串表示成功。running 表示写入或单步时未暂停，invalid 表示寄存器不存在、只读或数值超出掩码，idle 表示未能完成单条指令。即使失败也返回当前状态。
- registers 是 `[name,value,writableMask]` 的数组。name 区分大小写，数值和掩码均使用无符号整数。掩码为零表示只读，写入值在掩码之外的位必须全部为零。最终值以回读结果为准。
- architecture 为 nX-U8、nX-U16、ePS 或 T4x。nX 的 PC 为偶数字节偏移，完整地址为 CSR × 65536 + PC。DSR 是指令内的临时段寄存器。ePS 和 T4x 的 PC 使用字地址。T4x 的 SP 从 R8、R9 导出。
- 先发 `["pause",true]` 并等待暂停确认，再执行 step 或 write。单步后保持暂停。nX 在最多 65536 次芯片时钟内等待指令执行，期间外设和中断仍会推进。CPU 休眠时不强制解除待机。

参见 [TypeScript SDK](../../frontend/packages/sdk/index.ts) 和 [调试联调测试](../../frontend/test/debug.mjs)。

## 实例调试工具

请求为 `["debug",rid,"tool",op,...args]`，应答为 `["debug",rid,error,paused,"",[],data]`。错误时 data 为 null，非法参数、当前架构不支持的操作、无可用返回地址等返回 invalid。SDK 的 `client.tool(op,...args)` 成功时返回 data，失败时拒绝 Promise。下表中的地址、数量与数值均为无符号整数，开关均为布尔值，行号从 0 开始。完整结果类型见 SDK 的 DebugTools。

|op|按顺序传入的参数|结果或行为|
|---|---|---|
|caps|无|spaces 为 [名称,显示基址,单元数,位宽,可监视] 列表。unit 为代码地址单位 byte 或 word。labels、locks、trace、advanced 指示可用工具。liveMemory 表示运行时可写内存|
|watch|无|完整 pc、停止原因 reason、栈、跟踪状态及各架构的计数或模式。栈从内到外，行格式为 [PC,LR 或 null,SP,类型,可选 ER0,可选 ER2]|
|labels|无|[组,地址,长度,名称] 列表。Code 为代码地址，Ram 和 SFR 为数据地址|
|code|位置,是否按地址定位,可选行数|返回 index、total、pc、reason、breaks 和rows（默认 96 行，最多 512 行），每行 [地址,机器码,指令,引用地址或 -1,符号,目标符号]。按地址定位时保留前六行上下文|
|find|起始行号,搜索串,是否搜机器码|循环查找，返回匹配的代码地址或 null|
|export|起始行号|text 为最多 4096 条指令的文本，total 为总指令数|
|run|动作,目标地址|暂停时执行 over 或 out。ePS/T4x 另支持 free、to，仅 to 使用目标，其余传 0。通过帧确认停止|
|memory|空间名,显示地址,单元数|最多 4096 个单元，每单元占一个二进制字节，到区域末尾截断。返回 pc，按机型附加 sp、lr 和 cursor|
|poke|空间名,显示地址,值|写单个单元。liveMemory 为假时须先暂停。T4x 支持运行中编辑 Registers、WRAM（0–15）、DRAM 和 Rom（0–255）。写入 R8、R9 或 WRAM 显示地址 0x180–0x1FF 会清空调试调用栈并重置调试运行模式。代码改写后重新生成反汇编|
|points|无|exec 行为 [地址,启用,跳过次数,命中次数]，memory 行为 [地址,是否写,启用,命中暂停,比较数据,数据,掩码,跳过次数,命中次数]，另含 compare 和 target|
|exec|代码地址,删除,启用,跳过次数|设置或移除执行断点|
|break|数据地址,是否写,删除,启用,命中暂停,比较数据,数据,掩码,跳过次数|读写分别配置。仅 ePS/T4x 支持数据比较|
|compare|模式,目标值|模式 0–6 依次为关闭、等于、不等于、大于、小于、大于等于、小于等于。nX 使用 SP，ePS 使用 STKPTR|
|hits|数据地址,是否写|按时间倒序返回最近的记录。nX 最多返回 96 条并附栈和寄存器，读取前的值为 null。ePS/T4x 最多返回 512 条|
|clear|无|清除全部内存命中记录，保留断点配置|
|locks|无|[地址,当前值,是否锁定] 列表|
|lock|数据地址,动作,值|add 添加监视且保留已有锁，track 添加监视或解锁，freeze 锁定，write 更改跟踪或锁定的值，delete 移除。无须值时传 0，操作后返回列表|
|record|启用,容量,清空|配置 ePS 跟踪缓冲区|
|trace|倒序偏移|total 和最多 256 行 rows，每行 [指令计数,周期,PC,指令,下一 PC,A,STATUS]|

调试配置归实例所有。断开连接不移除断点、不解锁、不停止跟踪。重连后先查询能力及当前状态。代码地址与内存显示地址分开处理，例如 ePS 与 T4x 的 ROM 单元地址为代码字地址乘 2。请按空间基址和大小限制读写范围。
