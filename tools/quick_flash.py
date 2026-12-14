"""Local Windows GUI for flashing a prepared Ink29 firmware/resources package."""
from __future__ import annotations

import ctypes
import hashlib
import os
from pathlib import Path
import queue
import re
import subprocess
import threading
import time
from collections import deque
from datetime import datetime
import json
try:
    import tkinter as tk
    from tkinter import messagebox, ttk
    from tkinter.scrolledtext import ScrolledText
except ImportError as exc:
    # pythonw has no console; without this the launcher would just do nothing.
    ctypes.windll.user32.MessageBoxW(None, f"缺少 tkinter：{exc}\n请安装带 tkinter 的 Python 3。",
                                     "InkPartner 快捷烧录启动失败", 16)
    raise

from flash_device import open_port

ROOT = Path(__file__).resolve().parents[1]
STAGES = {"CHECK": "1 / 5  正在校验烧录包（无需编译）", "CONNECT": "2 / 5  正在连接设备",
          "ERASE": "3 / 5  正在清空芯片（删除旧设置）", "FLASH": "4 / 5  正在写入并校验",
          "BOOT": "5 / 5  正在检查启动与刷屏回执"}
STAGE_NAMES = {"CHECK": "校验", "CONNECT": "连接", "ERASE": "擦除", "FLASH": "写入", "BOOT": "启动检查"}
# Writes are limited by the serial link; the CH343 bridge handles these rates.
BAUDS = (921600, 2000000, 1500000, 460800, 115200)
# Port list refresh. A new board must be seen (and its port taken) well inside the
# 3 s scan period of software that probes new serial ports; listing costs about 6 ms.
REFRESH_MS = 150
RUNNING_HINT ="将先清空旧数据，再完整写入并检查启动，通常需要约 1 分钟。请勿拔线。"
LOG_KEEP = 30
IDF_PYTHON_ROOT = Path(r"C:\Espressif\tools\python")


def idf_python() -> str:
    """The ESP-IDF venv holds the pinned esptool; calling it directly skips ~4 s of IDF activation."""
    configured = os.environ.get("WEATHER_IDF_PYTHON")
    if configured:
        candidates = [Path(configured)]
    else:
        def version(path: Path):
            return tuple(int(n) for n in re.findall(r"\d+", path.parents[2].name))
        candidates = sorted(IDF_PYTHON_ROOT.glob("v5.5*/venv/Scripts/python.exe"), key=version, reverse=True)
    for candidate in candidates:
        if candidate.is_file():
            return str(candidate)
    raise RuntimeError("未找到 ESP-IDF 5.5 的 Python（C:\\Espressif\\tools\\python\\v5.5*\\venv）。"
                       "请安装 ESP-IDF 5.5，或用环境变量 WEATHER_IDF_PYTHON 指向其 python.exe。")


def prune_logs(directory: Path, keep: int = LOG_KEEP) -> None:
    """Leave room for one new log so at most `keep` remain."""
    logs = sorted(directory.glob("*.log"))
    for old in logs[:max(0, len(logs) - (keep - 1))]:
        try:
            old.unlink()
        except OSError:
            pass  # A log still open in an editor must not block flashing.


def diagnose(stage: str, output: str) -> str:
    """Suggestions are interpretations; the unmodified tool output remains available."""
    low = output.lower()
    if 'INK29_ERROR:' in output:
        detail = output.rsplit('INK29_ERROR:', 1)[1].strip()
        # The worker's own messages start with Chinese. A raw OS error on a Chinese
        # Windows merely contains some ("拒绝访问。") and still needs interpreting.
        if re.match(r'[\u4e00-\u9fff]', detail):
            return detail
    if "clearcommerror" in low or "writefile failed" in low or "getoverlappedresult failed" in low:
        return ("串口连接中途中断：设备被拔出、接触不良或供电不稳。检查数据线和接口后重试；"
                "刚插入的新板请稍等几秒再点。")
    if "could not open" in low and ("filenotfounderror" in low or "errno 2" in low):
        return "串口不存在：设备可能已拔出，或串口号已变化。确认设备已连接，在串口列表中重新选择后重试。"
    if "could not open port" in low or "permissionerror" in low or "access is denied" in low or "拒绝访问" in low:
        # Replugging would only restart whatever is probing the port.
        return ("串口被其他程序占用。请退出正在使用或会自动探测串口的程序"
                "（串口监视器、设备伴侣类桌面软件等）后重试；不必重新插拔 USB。")
    if "failed to connect" in low or "no serial data received" in low or "wrong boot mode" in low:
        return ("设备没有响应，未能进入下载模式。检查数据线并关闭占用串口的软件，重新插拔 USB，"
                "按一下 EN 后点击重试。IO0 是功能键，按住它不能进入下载模式。")
    if ("packet" in low and ("invalid" in low or "timed out" in low)) or "write timeout" in low or "serialexception" in low:
        return "串口传输中断或数据异常。换一条可靠的数据线、避免 USB 集线器，把烧录速度降到 460800 或 115200 后重试。"
    if any(x in low for x in ("partition table mismatch", "unexpected flash images", "application too large")):
        return "固件或分区安全检查未通过，已停止烧录。请检查应用大小、分区表及构建产物，不能通过擦除设备来绕过。"
    if "activation script not found" in low or "esp-idf 5.5 required" in low:
        return "ESP-IDF 5.5 环境不可用。检查本机 IDF 安装，或用 WEATHER_IDF_PROFILE 指向正确的激活脚本。"
    if "no module named" in low or "not recognized" in low or "无法将" in low:
        return "构建环境缺少命令或 Python 模块。请根据下方原始错误修复 ESP-IDF 环境。"
    if stage == "BUILD":
        return "编译失败，尚未开始烧录。请查看下方日志中的 error / FAILED 信息，修复后重试。"
    if stage == "CHECK":
        return "固件检查失败，尚未开始烧录。请查看下方原始错误。"
    return "烧录未完成。请查看下方原始错误，确认 USB 连接和串口；处理后可一键重试。"


class PortKeeper:
    """Keeps the chosen port open while the window is idle, so it is free at the click.

    Other software may probe every newly plugged serial port and hold it for a
    long time: Hachimodock scans every 3 s and keeps a silent board for 40 s.
    Opening the port first is the only way to have it; the worker takes over
    the moment this lets go.
    """

    def __init__(self, opener, interval: float = 0.1, start: bool = True):
        self.opener, self.interval = opener, interval
        self.lock = threading.Lock()
        self.wake = threading.Event()
        self.target = self.device = self.handle = None
        self.state = "idle"  # idle | held | busy (another program has it) | missing
        if start:
            threading.Thread(target=self.run, daemon=True).start()

    def want(self, device) -> None:
        """Hold `device` (None: hold nothing). Returns at once; the thread does the work."""
        if device != self.target:
            self.target = device
            self.wake.set()

    def release(self) -> None:
        """Let go now; called right before the worker opens the port."""
        with self.lock:
            self.target = None
            self.drop()

    def drop(self) -> None:
        handle, self.handle, self.device, self.state = self.handle, None, None, "idle"
        if handle is not None:
            try:
                handle.close()
            except Exception:
                pass  # The device may already be gone.

    def step(self) -> None:
        with self.lock:
            target = self.target
            if self.handle is not None:
                try:
                    alive = self.device == target and self.handle.in_waiting >= 0
                except Exception:
                    alive = False  # Unplugged: a handle left open would block the port's return.
                if not alive:
                    self.drop()
            if target and self.handle is None:
                try:
                    self.handle, self.device, self.state = self.opener(target), target, "held"
                except Exception as exc:
                    self.state = "busy" if "PermissionError" in str(exc) else "missing"

    def run(self) -> None:
        while True:
            self.step()
            self.wake.wait(self.interval)
            self.wake.clear()


MODES = {
    "ship": ("出货模式（推荐）：显示品牌页并休眠，用户按右侧 IO0 后进入配网",
             "已清空旧设置并完整烧录，品牌页已显示，设备已进入出货休眠。可直接拔线装箱；"
             "重新通电仍保持休眠，用户按一下右侧 IO0 后进入配网。"),
    "test": ("测试模式：烧录后直接进入配网",
             "已清空旧设置并完整烧录，启动和刷屏检查通过。请按屏幕提示重新配网。"),
}


def command(port: str, baud: int, check_only: bool = False, mode: str = "ship") -> list[str]:
    if not re.fullmatch(r"COM[1-9][0-9]*", port) or baud not in BAUDS or mode not in MODES:
        raise ValueError("串口、波特率或烧录模式无效")
    args = [idf_python(), "-u", str(ROOT / "tools/flash_device.py"),
            "--port", port, "--baud", str(baud), "--mode", mode]
    if check_only:
        args.append("--check-only")
    return args


def execute(args: list[str], log_path: Path, emit, mode: str = "ship", target: str = "") -> None:
    """Only an explicit success marker AND zero exit code mean success."""
    stage, success = "CHECK", False
    tail: deque[str] = deque(maxlen=160)
    started = stage_started = time.monotonic()
    durations: dict[str, float] = {}  # per stage, in first-seen order
    try:
        log_path.parent.mkdir(parents=True, exist_ok=True)
        with log_path.open("w", encoding="utf-8") as log:
            # The port identifies the board when a batch of logs is read afterwards.
            log.write(f"Ink29 quick flash | {datetime.now().isoformat()}\nProject: {ROOT}\n"
                      + (f"Target: {target}\n" if target else ""))
            with subprocess.Popen(args, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  encoding="utf-8", errors="replace", creationflags=subprocess.CREATE_NO_WINDOW,
                                  env={**os.environ, "PYTHONIOENCODING": "utf-8", "PYTHONUNBUFFERED": "1"}) as proc:
                for line in proc.stdout:
                    line = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", line).rstrip()
                    now = time.monotonic()
                    # Relative times locate the slow step on a real board.
                    log.write(f"[{now - started:6.1f}s] {line}\n")
                    log.flush()
                    tail.append(line)
                    emit("line", line)
                    if line.startswith("INK29_STAGE:"):
                        durations[stage] = durations.get(stage, 0.0) + now - stage_started
                        stage, stage_started = line.split(":", 1)[1], now
                        emit("stage", stage)
                    elif line.startswith("INK29_NOTE:"):
                        emit("note", line.split(":", 1)[1])
                    if line == "INK29_RESULT:FLASH_OK":
                        success = True
                code = proc.wait()
                end = time.monotonic()
                durations[stage] = durations.get(stage, 0.0) + end - stage_started
                summary = ("阶段用时：" + "，".join(f"{STAGE_NAMES.get(name, name)} {seconds:.1f} 秒"
                                                  for name, seconds in durations.items())
                           + f"；合计 {end - started:.1f} 秒")
                log.write(f"\n{summary}\nExit code: {code}\n")
                emit("line", summary)
        if code == 0 and success:
            emit("done", (True, MODES[mode][1]))
        else:
            emit("done", (False, diagnose(stage, "\n".join(tail)) + f"\n进程退出码：{code}；完整日志已保存在本机。"))
    except Exception as exc:
        try:
            with log_path.open("a", encoding="utf-8") as log:
                log.write(f"\n工具错误：{exc}\n")
        except OSError:
            pass  # The UI must still report failures when the log location is unwritable.
        emit("line", f"工具错误：{exc}")
        emit("done", (False, f"无法完成操作：{exc}"))


class FlashApp:
    def __init__(self, window: tk.Tk, keeper: PortKeeper | None = None):
        self.window, self.busy = window, False
        self.keeper = keeper or PortKeeper(open_port)
        self.hint_text = ""
        self.events: queue.Queue = queue.Queue()
        self.log_path: Path | None = None
        self.port_map = {}
        self.port_signature = None
        self.started = 0.0
        self.job = None     # (device, hwid) of the board being flashed
        self.result = None  # (device, hwid, ok, reason) while a finished result is on display
        window.title("InkPartner 2.9 · 快捷烧录")
        window.geometry("900x820")
        window.minsize(780, 740)
        window.configure(bg="#f3f5f8")
        window.protocol("WM_DELETE_WINDOW", self.close)
        window.option_add("*Font", ("Microsoft YaHei UI", 10))
        style = ttk.Style()
        style.theme_use("clam")
        style.configure("TFrame", background="#f3f5f8")
        style.configure("TLabel", background="#f3f5f8", foreground="#263343")
        style.configure("TButton", padding=(14, 9))
        style.configure("Primary.TButton", background="#176b59", foreground="white", font=("Microsoft YaHei UI", 13, "bold"), padding=(18, 13))
        style.map("Primary.TButton", background=[("disabled", "#adb8b5"), ("active", "#105747")])
        body = ttk.Frame(window, padding=24)
        body.pack(fill="both", expand=True)
        ttk.Label(body, text="InkPartner 2.9", font=("Microsoft YaHei UI", 23, "bold")).pack(anchor="w")
        ttk.Label(body, text="快捷烧录  /  ESP32-C3 · Board1", foreground="#687587").pack(anchor="w", pady=(3, 14))
        ttk.Label(body, text="覆盖式烧录：先清空芯片，再写入完整程序和资源。无需重新编译。").pack(anchor="w")
        try:
            pointer = json.loads((ROOT / 'build/quick-flash-current.json').read_text(encoding='utf-8'))
            package = json.loads((ROOT / pointer['folder'] / 'manifest.json').read_text(encoding='utf-8'))
            info = f"固件版本：{package['version']}  ·  包生成时间：{package['created'][:19].replace('T', ' ')} UTC"
        except (OSError, ValueError, KeyError):
            info = '尚未准备烧录包，请先运行 tools/prepare_quick_flash.ps1 一次。'
        ttk.Label(body, text=info, foreground="#687587").pack(anchor="w", pady=(4, 15))
        ports = ttk.Frame(body)
        ports.pack(fill="x")
        ttk.Label(ports, text="设备串口").pack(side="left", padx=(0, 12))
        self.port = ttk.Combobox(ports, state="readonly")
        self.port.pack(side="left", fill="x", expand=True)
        self.refresh_button = ttk.Button(ports, text="刷新", command=self.refresh_ports)
        self.refresh_button.pack(side="left", padx=(10, 0))
        options = ttk.Frame(body)
        options.pack(fill="x", pady=(12, 6))
        ttk.Label(options, text="烧录速度").pack(side="left", padx=(0, 12))
        self.baud = ttk.Combobox(options, state="readonly", width=12, values=[str(b) for b in BAUDS])
        self.baud.set(str(BAUDS[0]))
        self.baud.pack(side="left")
        ttk.Label(options, text="传输不稳定时改用 460800 或 115200", foreground="#687587").pack(side="left", padx=12)
        # Shipping is the default: a forgotten choice must never ship a board awake.
        self.mode = tk.StringVar(value="ship")
        modes = ttk.Frame(body)
        modes.pack(fill="x", pady=(6, 0))
        ttk.Label(modes, text="烧录模式").pack(side="left", anchor="n", padx=(0, 12))
        choices = ttk.Frame(modes)
        choices.pack(side="left", fill="x")
        self.mode_buttons = [ttk.Radiobutton(choices, text=label, value=key, variable=self.mode)
                             for key, (label, _) in MODES.items()]
        for button in self.mode_buttons:
            button.pack(anchor="w")
        self.hint = ttk.Label(body, text="", foreground="#687587", wraplength=720)
        self.hint.pack(anchor="w", pady=(5, 12))
        self.start_button = ttk.Button(body, text="一键清空并烧录", style="Primary.TButton", command=self.start)
        self.start_button.pack(fill="x")
        self.status = ttk.Label(body, text="准备就绪", font=("Microsoft YaHei UI", 12, "bold"))
        self.status.pack(anchor="w", pady=(18, 7))
        self.progress = ttk.Progressbar(body, mode="indeterminate")
        self.progress.pack(fill="x")
        self.reason = ttk.Label(body, text="连接设备后选择串口，再点击上方按钮。", wraplength=720)
        self.reason.pack(anchor="w", pady=(10, 12))
        row = ttk.Frame(body)
        row.pack(fill="x", pady=(0, 6))
        ttk.Label(row, text="运行日志", font=("Microsoft YaHei UI", 10, "bold")).pack(side="left")
        ttk.Button(row, text="打开完整日志", command=self.open_log).pack(side="right")
        ttk.Button(row, text="复制日志", command=self.copy_log).pack(side="right", padx=8)
        self.log = ScrolledText(body, height=10, wrap="word", bg="#17212e", fg="#d9e5f3",
                                font=("Consolas", 10), relief="flat", padx=12, pady=10, state="disabled")
        self.log.pack(fill="both", expand=True)
        ttk.Label(body, text="每次烧录都会删除旧 Wi-Fi 设置和配置。出货模式完成后屏幕停在品牌页并休眠，按 IO0 才进入配网。",
                  foreground="#687587").pack(anchor="w", pady=(12, 0))
        self.refresh_ports()
        self.keep()
        window.after(100, self.poll)
        window.after(REFRESH_MS, self.auto_refresh)

    def refresh_ports(self):
        if self.busy:
            return
        try:
            from serial.tools import list_ports
            ports = sorted(list_ports.comports(), key=lambda p: p.device)
            signature = tuple((p.device, p.description, p.hwid) for p in ports)
            if signature == self.port_signature:
                return
            old = self.port.get()
            self.port_map = {f"{p.device}  ·  {p.description}": p for p in ports}
            self.port["values"] = list(self.port_map)
            # Preserve a selection only while the same hardware remains present.
            previous = dict((d, h) for d, _, h in (self.port_signature or ()))
            same = old in self.port_map and previous.get(self.port_map[old].device) == self.port_map[old].hwid
            usb = [name for name, p in self.port_map.items() if p.vid is not None]
            self.port.set(old if same else usb[0] if len(usb) == 1 else "")
            self.port_signature = signature
            chosen = self.port.get()
            if self.result and not any((p.device, p.hwid) == self.result[:2] for p in ports):
                # The board behind the displayed result is gone; its failure (or
                # success) must not stand over the next board.
                device, _, ok, reason = self.result
                self.result = None
                self.progress.configure(value=0)
                self.start_button.configure(text="一键清空并烧录")
                self.status.configure(text="准备就绪" if chosen else "请选择设备串口", foreground="#263343")
                self.reason.configure(
                    text=(f"已识别到新设备 {self.port_map[chosen].device}，核对后点击上方按钮开始。" if chosen
                          else "请连接设备并选择目标串口。")
                    + f"\n上一块板（{device}）：" + ("烧录成功" if ok else "操作失败 — " + reason.splitlines()[0]))
            elif chosen and self.status.cget("text") in ("请选择设备串口", "请核对设备串口"):
                self.status.configure(text="准备就绪", foreground="#263343")
                self.reason.configure(text="已识别到设备。核对串口后，点击上方按钮开始。")
            self.hint_text = ("自动识别到一个 USB 串口，请核对设备。" if len(usb) == 1 else
                              "请选择目标设备串口。插拔 USB 可帮助识别；列表会自动刷新。" if ports else
                              "未发现串口：请连接 USB 数据线，并确认 CH343 驱动已安装。")
        except Exception as exc:
            self.port_map = {}
            self.port.set("")
            self.hint_text = f"串口枚举失败：{exc}。需 Python pyserial 模块。"

    def keep(self):
        """Hold the chosen port while idle so no other program has it at the click."""
        chosen = self.port_map.get(self.port.get())
        # A board that just passed is finished; leave its port (and its reset lines) alone.
        passed = bool(self.result and self.result[2] and chosen and (chosen.device, chosen.hwid) == self.result[:2])
        device = None if self.busy or chosen is None or passed else chosen.device
        self.keeper.want(device)
        note = {"held": f" 已为烧录占住 {device}，可随时开始。",
                "busy": f" {device} 正被其他程序占用（自动探测串口的软件最长约 40 秒），释放后本工具立即接管；"
                        "现在点击也会自动等待，不必重新插拔。"}.get(self.keeper.state if device else "idle", "")
        if self.hint.cget("text") != self.hint_text + note:
            self.hint.configure(text=self.hint_text + note)

    def auto_refresh(self):
        self.refresh_ports()
        self.keep()
        self.window.after(REFRESH_MS, self.auto_refresh)

    def start(self):
        if self.busy:
            return
        chosen = self.port.get()
        self.refresh_ports()
        current = self.port.get()
        if chosen not in self.port_map or chosen != current:
            if current:
                # The list moved to another board under the click: erasing needs one look first.
                self.status.configure(text="请核对设备串口", foreground="#a14b20")
                self.reason.configure(text=f"设备已更换，当前选中 {self.port_map[current].device}。请核对后再点击一次。")
            else:
                self.status.configure(text="请选择设备串口", foreground="#a14b20")
                self.reason.configure(text="尚未选择串口，或设备已拔出。请连接设备并从列表选择目标串口。")
            return
        try:
            mode = self.mode.get()
            port = self.port_map[chosen]
            args = command(port.device, int(self.baud.get()), mode=mode)
            logs = ROOT / "build/quick-flash-logs"
            prune_logs(logs)
            self.log_path = logs / (datetime.now().strftime("%Y%m%d-%H%M%S-%f") + ".log")
        except Exception as exc:
            self.status.configure(text="无法开始", foreground="#a14b20")
            self.reason.configure(text=str(exc))
            return
        self.busy, self.started = True, time.monotonic()
        self.job, self.result = (port.device, port.hwid), None
        self.port.configure(state="disabled")
        self.baud.configure(state="disabled")
        for button in self.mode_buttons:
            button.configure(state="disabled")
        self.refresh_button.configure(state="disabled")
        self.start_button.configure(state="disabled", text="正在处理，请稍候…")
        self.status.configure(text=STAGES["CHECK"], foreground="#176b59")
        self.reason.configure(text=RUNNING_HINT)
        self.log.configure(state="normal")
        self.log.delete("1.0", "end")
        self.log.configure(state="disabled")
        target = f"{chosen} | {self.baud.get()} baud | {MODES[mode][0]} | 点击时串口：{self.keeper.state}"
        self.keeper.release()  # the worker opens the port a moment later
        self.append(f"目标：{target}\n日志：{self.log_path}")
        self.progress.configure(mode="indeterminate")
        self.progress.start(12)
        threading.Thread(target=execute, args=(args, self.log_path, lambda kind, data: self.events.put((kind, data)), mode, target), daemon=True).start()

    def append(self, text):
        self.log.configure(state="normal")
        self.log.insert("end", text + "\n")
        if int(self.log.index("end-1c").split(".")[0]) > 1500:
            self.log.delete("1.0", "300.0")
        self.log.see("end")
        self.log.configure(state="disabled")

    def poll(self):
        for _ in range(100):
            try:
                kind, data = self.events.get_nowait()
            except queue.Empty:
                break
            if kind == "line":
                self.append(data)
            elif kind == "stage":
                self.status.configure(text=STAGES.get(data, data))
                self.reason.configure(text=RUNNING_HINT)  # a waiting note ends with its stage
            elif kind == "note":
                self.reason.configure(text=data)
            elif kind == "done":
                ok, reason = data
                self.busy = False
                self.result = (*self.job, ok, reason)
                self.progress.stop()
                self.progress.configure(mode="determinate", value=100 if ok else 0)
                elapsed = int(time.monotonic() - self.started)
                self.status.configure(text=f"{'烧录成功' if ok else '操作失败'} · 用时 {elapsed} 秒", foreground="#176b59" if ok else "#b13b35")
                self.reason.configure(text=reason)
                self.start_button.configure(state="normal", text="再次清空并烧录" if ok else "一键重试")
                self.port.configure(state="readonly")
                self.baud.configure(state="readonly")
                for button in self.mode_buttons:
                    button.configure(state="normal")
                self.refresh_button.configure(state="normal")
        self.window.after(100, self.poll)

    def open_log(self):
        if self.log_path and self.log_path.exists():
            os.startfile(self.log_path)
        else:
            messagebox.showinfo("运行日志", "开始烧录后会自动保存完整日志。", parent=self.window)

    def copy_log(self):
        text = self.log_path.read_text(encoding="utf-8", errors="replace") if self.log_path and self.log_path.exists() else self.log.get("1.0", "end-1c")
        self.window.clipboard_clear()
        self.window.clipboard_append(text)

    def close(self):
        if self.busy:
            messagebox.showinfo("正在处理", "烧录或启动检查正在进行，请等待结果后再关闭窗口，以免中断写入。", parent=self.window)
            return
        self.keeper.release()
        self.window.destroy()


def main():
    # One UI per checkout prevents accidental double-clicks launching concurrent builds.
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateMutexW.argtypes = (ctypes.c_void_p, ctypes.c_bool, ctypes.c_wchar_p)
    kernel.CreateMutexW.restype = ctypes.c_void_p
    name = "Local\\Ink29QuickFlash-" + hashlib.sha256(str(ROOT).lower().encode()).hexdigest()[:20]
    handle = kernel.CreateMutexW(None, False, name)
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    if ctypes.get_last_error() == 183:
        ctypes.windll.user32.MessageBoxW(None, "快捷烧录工具已经打开，请切换到已有窗口。", "InkPartner 2.9", 64)
        return
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(1)
    except (AttributeError, OSError):
        pass
    window = tk.Tk()
    FlashApp(window)
    window.mainloop()
    kernel.CloseHandle.argtypes = (ctypes.c_void_p,)
    kernel.CloseHandle(handle)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        ctypes.windll.user32.MessageBoxW(None, str(exc), "InkPartner 快捷烧录启动失败", 16)
        raise
