# 2.9 寸设备配网

## 用户流程

1. 按现有配置键方式进入设置；手机扫描屏幕二维码连接 `EPD29-XXXX`。未自动弹页时浏览器打开 `http://192.168.4.1`。
2. 页面自动扫描；选择 2.4 GHz Wi-Fi、输入密码并点击「连接并验证」。隐藏网络使用「手动输入」。同名原网络可留空沿用已保存密码，开放网络明确选择无密码。
3. 自动识别地区并获取天气；有误时搜索城市/区县，选择带所属省市的候选。
4. 「更多设置」可调整时钟、天气更新频率/时段、屏幕型号。点击「完成设置」才原子保存并刷新屏幕，之后热点关闭。

正常窗口 10 分钟；断网休眠恢复入口的 5 分钟窗口由独立离线策略控制。剩余时间来自设备单调时钟。短暂断连只显示重连状态，不推断设置已经完成或超时。超时不提交草稿。

## HTTP 接口

页面和接口均由设备提供，不依赖 CDN。JSON 响应禁止缓存；密码和旧天气密钥不会由接口返回。

| 路径（前缀 `/api/v1`） | 方法 | 行为 |
|---|---|---|
| `/status` | GET | 剩余秒数、open/finished/expired、busy、Wi-Fi/天气验证状态、作业、扫描/搜索结果、天气地区摘要 |
| `/config` | GET | 当前会话草稿及 `has_wifi_password` / `open_network`；刷新页面可恢复 |
| `/config` | POST | 合并并校验草稿，不写闪存；字段见下方 |
| `/wifi/scan` | GET | 启动最多 5 秒扫描，返回 202 和 `job_id` |
| `/wifi/connect` | POST | 提交 `wifi_ssid`、`password`、`open_network` 并启动联网验证 |
| `/location` | GET | 验证当前地区；自动模式重新定位，手动模式保持地区 |
| `/location` | POST | `{location_auto:true}` 或 `{location_auto:false,location_id,location_name}`，更新草稿并获取天气 |
| `/location/search?q=...` | GET | 搜索城市/区县，过滤景区和重复编号；返回异步作业 |
| `/time/sync` | POST | `{epoch: Unix秒}`。仅在设备时间不可信时采用手机时间（返回 `applied`），供首次请求和调度使用；联网成功后改由 NTP 校准，已可信的 NTP/HTTP Date 时间不会被手机覆盖 |
| `/finish/ack` | POST | 页面确认已显示完成页，结束响应恢复宽限期 |
| `/finish` | POST | 检查当下联网、天气日期和验证状态，原子保存；完成响应后复用天气刷新，再关闭热点 |

草稿字段：`wifi_ssid`、`password`、`open_network`、`invalidate_network`、`location_auto`、`location_id`、`location_name`、`screen`、`showtime`、`interval_minutes`、`start`、`end`、`pages`、`stocks`。拒绝未知字段和重复键。`pages` 为按顺序排列的 1–4 个不重复页面名（`weather`/`calendar`/`chart`/`list`），`stocks` 为 1–5 个 `sh`/`sz`/`bj` 加 6 位数字的代码（逗号或空格分隔，不区分大小写，去重后保存为小写）。屏幕只接受 `epd2in9d`/`wx29`，更新频率 30–240 分钟且为 30 的倍数，时段为同一天的 `[start,end)`。

慢操作在主任务串行执行，HTTP 服务继续响应；`/status.job` 的 `id/kind/state/error` 表示运行中、完成或失败。忙时新操作返回 409；窗口关闭返回 410；校验失败返回 400；持久化失败返回 500。旧 `/saveconfig` 和 `/reset` 不再提供写入或退出能力，避免绕过验证。

验证和保存规则：网络身份或密码变化使 Wi-Fi/天气验证均失效；地区变化只使天气失效；显示设置变化不使网络验证失效。所有草稿只有在完成时保存，刷新不会把「已保存 Wi-Fi」误认为本次已连接。原配置凭据留在私有会话快照中，切回原网络可继续留空沿用。写入失败保留热点和原配置。

## 天气数据

固定 HTTPS 主机 `wgeo.weather.com.cn`（IP 地区）、`toy1.weather.com.cn`（地区搜索）、`d1.weather.com.cn`（天气）；设置中国天气网 Referer 和设备 User-Agent，启用 CA 证书校验，禁止自动重定向。单个响应最多 16 KiB，定位/搜索默认 12 秒，完整天气链默认 22 秒总预算。提取 JS 对象/JSONP 中的数据，不执行远程 JavaScript。

地区编号不存在时，天气接口返回 404 或 302 跳转到 `weather_error_404` 页面，两者都按"该地区暂不可用，请重新选择"处理。预报按北京时间日期匹配今天和明天；校验日期、温湿度和温度区间。AQI 缺失显示 `--`，晚间缺少当日最高温时明确显示 `--`。农历、图标和天气布局沿用本工程。正常运行缓存地区编号，重新进入配网或修改自动地区时重新定位。手动地区不随网络 IP 改变。

完成响应恢复：保存后最多保持 HTTP/热点 15 秒供 `/status` 查询成功状态；页面显示完成后自动发送 `/finish/ack`，立即进入刷新与关闭。重复 `/finish` 不重复写入。
