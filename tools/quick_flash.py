"""Local Windows GUI for flashing a prepared Ink29 firmware/resources package."""
from __future__ import annotations

import ctypes
import hashlib
import os
from pathlib import Path
import queue
import re
import shutil
import subprocess
import threading
import time
from collections import deque
from datetime import datetime
import tkinter as tk
import json
from tkinter import messagebox, ttk
from tkinter.scrolledtext import ScrolledText

ROOT = Path(__file__).resolve().parents[1]
STAGES = {"CHECK": "1 / 5  正在校验烧录包（无需编译）", "CONNECT": "2 / 5  正在连接设备",
          "ERASE": "3 / 5  正在清空芯片（删除旧设置）", "FLASH": "4 / 5  正在写入并校验",
          "BOOT": "5 / 5  正在检查启动与刷屏回执"}


def diagnose(stage: str, output: str) -> str:
    """Suggestions are interpretations; the unmodified tool output remains available."""
    low = output.lower()
    if 'INK29_ERROR:' in output:
        detail = output.rsplit('INK29_ERROR:', 1)[1].strip()
        if re.search(r'[\u4e00-\u9fff]', detail):
            return detail
    if "could not open port" in low or "permissionerror" in low or "access is denied" in low or "拒绝访问" in low:
        return "串口无法打开，可能被占用或设备已断开。关闭 VS Code 串口监视器等串口软件，重新插拔 USB 后重试。"
    if "failed to connect" in low or "no serial data received" in low or "wrong boot mode" in low:
        return ("设备没有响应，未能进入下载模式。检查数据线并关闭占用串口的软件，重新插拔 USB，"
                "按一下 EN 后点击重试。IO0 是功能键，按住它不能进入下载模式。")
    if ("packet" in low and ("invalid" in low or "timed out" in low)) or "write timeout" in low or "serialexception" in low:
        return "串口传输中断或数据异常。换一条可靠的数据线、避免 USB 集线器，并选择 115200 波特率重试。"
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


MODES = {
    "ship": ("出货模式（推荐）：显示品牌页并休眠，用户按右侧 IO0 后进入配网",
             "已清空旧设置并完整烧录，品牌页已显示，设备已进入出货休眠。可直接拔线装箱；"
             "重新通电仍保持休眠，用户按一下右侧 IO0 后进入配网。"),
    "test": ("测试模式：烧录后直接进入配网",
             "已清空旧设置并完整烧录，启动和刷屏检查通过。请按屏幕提示重新配网。"),
}


def command(port: str, baud: int, check_only: bool = False, mode: str = "ship") -> list[str]:
    if not re.fullmatch(r"COM[1-9][0-9]*", port) or baud not in (115200, 460800) or mode not in MODES:
        raise ValueError("串口、波特率或烧录模式无效")
    pwsh = shutil.which("pwsh.exe")
    if not pwsh:
        raise RuntimeError("未找到 PowerShell 7（pwsh.exe），请安装后重新打开工具。")
    args = [pwsh, "-NoLogo", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
            "-File", str(ROOT / "tools/quick_flash_run.ps1"), "-Port", port, "-Baud", str(baud), "-Mode", mode]
    if check_only:
        args.append("-CheckOnly")
    return args


def execute(args: list[str], log_path: Path, emit, mode: str = "ship") -> None:
    """Only an explicit success marker AND zero exit code mean success."""
    stage, success = "CHECK", False
    tail: deque[str] = deque(maxlen=160)
    try:
        log_path.parent.mkdir(parents=True, exist_ok=True)
        with log_path.open("w", encoding="utf-8") as log:
            log.write(f"Ink29 quick flash | {datetime.now().isoformat()}\nProject: {ROOT}\n")
            with subprocess.Popen(args, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  encoding="utf-8", errors="replace", creationflags=subprocess.CREATE_NO_WINDOW,
                                  env={**os.environ, "PYTHONIOENCODING": "utf-8", "PYTHONUNBUFFERED": "1"}) as proc:
                for line in proc.stdout:
                    line = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", line).rstrip()
                    log.write(line + "\n")
                    log.flush()
                    tail.append(line)
                    emit("line", line)
                    if line.startswith("INK29_STAGE:"):
                        stage = line.split(":", 1)[1]
                        emit("stage", stage)
                    if line == "INK29_RESULT:FLASH_OK":
                        success = True
                code = proc.wait()
                log.write(f"\nExit code: {code}\n")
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
    def __init__(self, window: tk.Tk):
        self.window, self.busy = window, False
        self.events: queue.Queue = queue.Queue()
        self.log_path: Path | None = None
        self.port_map = {}
        self.port_signature = None
        self.started = 0.0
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
        self.baud = ttk.Combobox(options, state="readonly", width=12, values=("460800", "115200"))
        self.baud.set("460800")
        self.baud.pack(side="left")
        ttk.Label(options, text="传输不稳定时选择 115200", foreground="#687587").pack(side="left", padx=12)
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
        window.after(100, self.poll)
        window.after(2000, self.auto_refresh)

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
            if self.port.get() and self.status.cget("text") == "请选择设备串口":
                self.status.configure(text="准备就绪", foreground="#263343")
                self.reason.configure(text="已识别到设备。核对串口后，点击上方按钮开始。")
            self.hint.configure(text="自动识别到一个 USB 串口，请核对设备。" if len(usb) == 1 else
                                "请选择目标设备串口。插拔 USB 可帮助识别；列表会自动刷新。" if ports else
                                "未发现串口：请连接 USB 数据线，并确认 CH343 驱动已安装。")
        except Exception as exc:
            self.port_map = {}
            self.port.set("")
            self.hint.configure(text=f"串口枚举失败：{exc}。需 Python pyserial 模块。")

    def auto_refresh(self):
        self.refresh_ports()
        self.window.after(2000, self.auto_refresh)

    def start(self):
        if self.busy:
            return
        chosen = self.port.get()
        self.refresh_ports()
        if chosen not in self.port_map or chosen != self.port.get():
            self.status.configure(text="请选择设备串口", foreground="#a14b20")
            self.reason.configure(text="尚未选择串口，或设备已拔出。请连接设备并从列表选择目标串口。")
            return
        try:
            mode = self.mode.get()
            args = command(self.port_map[chosen].device, int(self.baud.get()), mode=mode)
            self.log_path = ROOT / "build/quick-flash-logs" / (datetime.now().strftime("%Y%m%d-%H%M%S-%f") + ".log")
        except Exception as exc:
            self.status.configure(text="无法开始", foreground="#a14b20")
            self.reason.configure(text=str(exc))
            return
        self.busy, self.started = True, time.monotonic()
        self.port.configure(state="disabled")
        self.baud.configure(state="disabled")
        for button in self.mode_buttons:
            button.configure(state="disabled")
        self.refresh_button.configure(state="disabled")
        self.start_button.configure(state="disabled", text="正在处理，请稍候…")
        self.status.configure(text=STAGES["CHECK"], foreground="#176b59")
        self.reason.configure(text="将先清空旧数据，再完整写入并检查启动，通常需要约 1 分钟。请勿拔线。")
        self.log.configure(state="normal")
        self.log.delete("1.0", "end")
        self.log.configure(state="disabled")
        self.append(f"目标：{chosen} | {self.baud.get()} baud | {MODES[mode][0]}\n日志：{self.log_path}")
        self.progress.configure(mode="indeterminate")
        self.progress.start(12)
        threading.Thread(target=execute, args=(args, self.log_path, lambda kind, data: self.events.put((kind, data)), mode), daemon=True).start()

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
            elif kind == "done":
                ok, reason = data
                self.busy = False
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
