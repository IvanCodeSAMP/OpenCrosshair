#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""
OpenCrosshair — открытый оверлей-прицел с окном настроек.

Возможности:
- прозрачный оверлей поверх всех окон, клики проходят сквозь;
- принудительный top-most (Win32 SetWindowPos) + авто-подтверждение;
- окно настроек открывается при запуске (F10 или трей; --no-settings отключает);
- стили, цвета, размеры, прозрачность, выбор монитора;
- смещение прицела от центра по X/Y (±200 px);
- живой предпросмотр прицела;
- настройка глобальных хоткеев с клавиатуры;
- система профилей-конфигов (папка profiles/, рядом с exe в режиме EXE).

Зависимости:
    pip install PySide6 pynput

Запуск:
    python open_crosshair.py
    python open_crosshair.py --no-settings
    python open_crosshair.py --profile sniper
    python open_crosshair.py --list-monitors

Сборка в EXE:
    pyinstaller --noconfirm --onedir --windowed --name OpenCrosshair open_crosshair.py
"""

from __future__ import annotations

import argparse
import ctypes
import json
import sys
from copy import deepcopy
from pathlib import Path

try:
    from PySide6.QtWidgets import (
        QApplication, QWidget, QTabWidget, QFormLayout, QVBoxLayout,
        QHBoxLayout, QGridLayout, QComboBox, QSpinBox, QSlider, QCheckBox,
        QPushButton, QLabel, QColorDialog, QSystemTrayIcon, QMenu,
        QMessageBox, QGroupBox, QInputDialog,
    )
    from PySide6.QtCore import Qt, QRect, QObject, QPointF, Signal, QTimer
    from PySide6.QtGui import QPainter, QColor, QPen, QBrush, QIcon, QPixmap
except ImportError as exc:
    raise SystemExit(f"Нужен PySide6: pip install PySide6 ({exc})")

try:
    from pynput import keyboard
except ImportError:
    keyboard = None


APP_NAME = "OpenCrosshair"

# В режиме EXE (PyInstaller) профили лежат рядом с exe,
# а не во временной папке сборки.
if getattr(sys, "frozen", False):
    BASE_DIR = Path(sys.executable).resolve().parent
else:
    BASE_DIR = Path(__file__).resolve().parent

PROFILES_DIR = BASE_DIR / "profiles"
ACTIVE_FILE = BASE_DIR / "active_profile.txt"

OFFSET_MIN = -200
OFFSET_MAX = 200

STYLES = ["cross", "cross_dot", "dot", "circle", "circle_dot", "none"]

COLOR_CYCLE = [
    "#00FF00", "#FF0000", "#00FFFF",
    "#FF00FF", "#FFFF00", "#FFFFFF", "#000000",
]

HOTKEY_ACTIONS = [
    ("toggle", "Показать / скрыть прицел"),
    ("open_settings", "Открыть настройки"),
    ("next_style", "Следующий стиль"),
    ("next_color", "Следующий цвет"),
    ("exit", "Выход из программы"),
]

DEFAULT_CONFIG = {
    "visible": True,
    "style": "cross_dot",
    "color": "#00FF00",
    "outline_color": "#000000",
    "opacity": 0.95,
    "size": 10,
    "thickness": 2,
    "gap": 5,
    "dot_size": 3,
    "outline_width": 1,
    "circle_radius": 10,
    "circle_thickness": 2,
    "offset_x": 0,
    "offset_y": 0,
    "monitor": "primary",
    "hotkeys": {
        "toggle": "<f9>",
        "open_settings": "<f10>",
        "next_style": "<f11>",
        "next_color": "<f12>",
        "exit": "<ctrl>+<f12>",
    },
}


# ---------------------------------------------------------------- top-most (Win32)

HWND_TOPMOST = -1
SWP_NOMOVE = 0x0002
SWP_NOSIZE = 0x0001
SWP_NOACTIVATE = 0x0010


def force_topmost(hwnd: int) -> None:
    """Принудительно поднимает окно в самый верх Z-порядка Windows."""
    if not sys.platform.startswith("win"):
        return
    try:
        ctypes.windll.user32.SetWindowPos(
            hwnd, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)
    except Exception:
        pass


# ---------------------------------------------------------------- профили

def ensure_dirs() -> None:
    PROFILES_DIR.mkdir(parents=True, exist_ok=True)


def profile_path(name: str) -> Path:
    return PROFILES_DIR / f"{name}.json"


def list_profiles() -> list[str]:
    ensure_dirs()
    return sorted(p.stem for p in PROFILES_DIR.glob("*.json"))


def read_profile(name: str) -> dict:
    cfg = deepcopy(DEFAULT_CONFIG)
    path = profile_path(name)
    if path.exists():
        try:
            user = json.loads(path.read_text(encoding="utf-8"))
            if isinstance(user, dict):
                hk = user.pop("hotkeys", None)
                cfg.update(user)
                if isinstance(hk, dict):
                    cfg["hotkeys"].update(hk)
        except Exception as exc:
            print(f"Ошибка чтения профиля {name}: {exc}")
    return cfg


def write_profile(name: str, cfg: dict) -> None:
    ensure_dirs()
    profile_path(name).write_text(
        json.dumps(cfg, indent=2, ensure_ascii=False),
        encoding="utf-8",
    )


def get_active_name() -> str:
    try:
        return ACTIVE_FILE.read_text(encoding="utf-8").strip() or "default"
    except Exception:
        return "default"


def set_active_name(name: str) -> None:
    try:
        ACTIVE_FILE.write_text(name, encoding="utf-8")
    except Exception:
        pass


# ---------------------------------------------------------------- отрисовка

def draw_crosshair(painter: QPainter, cfg: dict, cx: float, cy: float) -> None:
    """Рисует прицел по центру (cx, cy) с учётом смещения из cfg."""
    style = str(cfg.get("style", "cross")).lower().strip()
    if style == "none":
        return

    # Смещение от центра, ±200 px
    try:
        cx += max(OFFSET_MIN, min(OFFSET_MAX, float(cfg.get("offset_x", 0))))
        cy += max(OFFSET_MIN, min(OFFSET_MAX, float(cfg.get("offset_y", 0))))
    except Exception:
        pass

    color = QColor(cfg.get("color", "#00ff00"))
    outline_color = QColor(cfg.get("outline_color", "#000000"))
    if not color.isValid():
        color = QColor("#00ff00")
    if not outline_color.isValid():
        outline_color = QColor("#000000")

    try:
        size = max(0, int(cfg.get("size", 10)))
        thickness = max(1, int(cfg.get("thickness", 2)))
        gap = max(0, int(cfg.get("gap", 5)))
        dot_size = max(0.0, float(cfg.get("dot_size", 3)))
        outline_width = max(0, int(cfg.get("outline_width", 1)))
        circle_radius = max(0, int(cfg.get("circle_radius", 10)))
        circle_thickness = max(1, int(cfg.get("circle_thickness", 2)))
    except Exception:
        size, thickness, gap = 10, 2, 5
        dot_size, outline_width = 3.0, 1
        circle_radius, circle_thickness = 10, 2

    def draw_cross(width: int, col: QColor) -> None:
        pen = QPen(col)
        pen.setWidth(width)
        pen.setStyle(Qt.PenStyle.SolidLine)
        pen.setCapStyle(Qt.PenCapStyle.FlatCap)
        pen.setJoinStyle(Qt.PenJoinStyle.MiterJoin)
        painter.setPen(pen)
        painter.drawLine(int(cx - gap - size), int(cy), int(cx - gap), int(cy))
        painter.drawLine(int(cx + gap), int(cy), int(cx + gap + size), int(cy))
        painter.drawLine(int(cx), int(cy - gap - size), int(cx), int(cy - gap))
        painter.drawLine(int(cx), int(cy + gap), int(cx), int(cy + gap + size))

    def draw_circle(width: int, col: QColor) -> None:
        painter.setBrush(Qt.BrushStyle.NoBrush)
        pen = QPen(col)
        pen.setWidth(width)
        pen.setStyle(Qt.PenStyle.SolidLine)
        pen.setCapStyle(Qt.PenCapStyle.RoundCap)
        pen.setJoinStyle(Qt.PenJoinStyle.RoundJoin)
        painter.setPen(pen)
        r = circle_radius
        painter.drawEllipse(int(cx - r), int(cy - r), int(2 * r), int(2 * r))

    def draw_dot(col: QColor, radius: float) -> None:
        painter.setPen(Qt.PenStyle.NoPen)
        painter.setBrush(QBrush(col))
        if radius > 0:
            painter.drawEllipse(QPointF(cx, cy), radius, radius)

    if style in {"cross", "cross_dot"}:
        if outline_width > 0:
            draw_cross(thickness + 2 * outline_width, outline_color)
        draw_cross(thickness, color)

    if style in {"circle", "circle_dot"} and circle_radius > 0:
        if outline_width > 0:
            draw_circle(circle_thickness + 2 * outline_width, outline_color)
        draw_circle(circle_thickness, color)

    if style in {"dot", "cross_dot", "circle_dot"} and dot_size > 0:
        radius = dot_size / 2.0
        if outline_width > 0:
            draw_dot(outline_color, radius + outline_width)
        draw_dot(color, radius)


# ---------------------------------------------------------------- оверлей

class CrosshairOverlay(QWidget):
    """Прозрачное окно поверх всех окон, рисует прицел."""

    def __init__(self, geometry: QRect) -> None:
        super().__init__()
        self._cfg: dict = {}

        flags = (
            Qt.WindowType.FramelessWindowHint
            | Qt.WindowType.WindowStaysOnTopHint
            | Qt.WindowType.Tool
            | Qt.WindowType.WindowDoesNotAcceptFocus
            | Qt.WindowType.WindowTransparentForInput
        )
        self.setWindowFlags(flags)
        self.setAttribute(Qt.WidgetAttribute.WA_TranslucentBackground)
        self.setAttribute(Qt.WidgetAttribute.WA_ShowWithoutActivating)
        self.setAttribute(Qt.WidgetAttribute.WA_TransparentForMouseEvents)
        self.setFocusPolicy(Qt.FocusPolicy.NoFocus)
        self.setGeometry(geometry)
        self.setWindowTitle(APP_NAME)

    def apply_config(self, cfg: dict) -> None:
        self._cfg = cfg
        try:
            opacity = max(0.0, min(1.0, float(cfg.get("opacity", 1.0))))
        except Exception:
            opacity = 1.0
        self.setWindowOpacity(opacity)
        if cfg.get("visible", True):
            self.show()
            force_topmost(int(self.winId()))
        else:
            self.hide()
        self.update()

    def paintEvent(self, event) -> None:
        if not self._cfg:
            return
        painter = QPainter(self)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing)
        try:
            draw_crosshair(painter, self._cfg,
                           self.width() / 2.0, self.height() / 2.0)
        finally:
            painter.end()


class PreviewWidget(QWidget):
    """Предпросмотр прицела в окне настроек."""

    def __init__(self) -> None:
        super().__init__()
        self.setMinimumSize(220, 220)
        self._cfg: dict = {}

    def set_cfg(self, cfg: dict) -> None:
        self._cfg = cfg
        self.update()

    def paintEvent(self, event) -> None:
        painter = QPainter(self)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing)
        painter.fillRect(self.rect(), QColor("#1e1e2e"))
        if self._cfg:
            draw_crosshair(painter, self._cfg,
                           self.width() / 2.0, self.height() / 2.0)
        painter.end()


# ---------------------------------------------------------------- хоткеи

class HotkeyBridge(QObject):
    triggered = Signal(str)


class KeyCaptureButton(QPushButton):
    """Кнопка перехвата комбинации клавиш для хоткеев."""

    captured = Signal(str)

    def __init__(self, combo: str = "") -> None:
        super().__init__(combo or "—")
        self._combo = combo
        self._listener = None
        self.clicked.connect(self._start)
        self.captured.connect(self._on_captured)

    def set_combo(self, combo: str) -> None:
        self._combo = combo
        self.setText(combo or "—")

    def _start(self) -> None:
        if keyboard is None or self._listener is not None:
            return
        self.setText("Нажмите комбинацию...")
        mods: set[str] = set()

        def name_of(key):
            try:
                if key.char:
                    return key.char.lower()
            except AttributeError:
                pass
            return getattr(key, "name", None)

        def on_press(key) -> None:
            n = name_of(key)
            if n is None:
                return
            if n in ("ctrl_l", "ctrl_r"):
                mods.add("ctrl"); return
            if n in ("alt_l", "alt_r", "alt_gr"):
                mods.add("alt"); return
            if n in ("shift_l", "shift_r"):
                mods.add("shift"); return
            if n in ("cmd", "cmd_l", "cmd_r"):
                mods.add("cmd"); return
            if n == "esc":
                self._stop()
                self.captured.emit("")
                return
            order = [m for m in ("ctrl", "alt", "shift", "cmd") if m in mods]
            combo = "+".join([f"<{m}>" for m in order] + [f"<{n}>"])
            self._stop()
            self.captured.emit(combo)

        self._listener = keyboard.Listener(on_press=on_press)
        self._listener.daemon = True
        self._listener.start()

    def _stop(self) -> None:
        if self._listener is not None:
            try:
                self._listener.stop()
            except Exception:
                pass
            self._listener = None

    def _on_captured(self, combo: str) -> None:
        if combo:
            self.set_combo(combo)
        else:
            self.setText(self._combo or "—")


# ---------------------------------------------------------------- настройки

class SettingsWindow(QWidget):
    def __init__(self, controller: "AppController") -> None:
        super().__init__()
        self.controller = controller
        self._loading = False
        self._color = "#00FF00"
        self._outline_color = "#000000"
        self.hotkey_buttons: dict[str, KeyCaptureButton] = {}

        self.setWindowTitle(f"{APP_NAME} — настройки")
        self.resize(640, 600)

        root = QVBoxLayout(self)
        tabs = QTabWidget(self)
        root.addWidget(tabs)

        # ---------------- вкладка «Прицел»
        tab_x = QWidget()
        lay_x = QHBoxLayout(tab_x)

        box = QGroupBox("Прицел")
        form = QFormLayout(box)

        self.chk_visible = QCheckBox("Показывать прицел")
        form.addRow(self.chk_visible)

        self.cmb_style = QComboBox()
        for s in STYLES:
            self.cmb_style.addItem(s, s)
        form.addRow("Стиль:", self.cmb_style)

        self.btn_color = QPushButton()
        self.btn_color.clicked.connect(lambda: self._pick_color("color"))
        form.addRow("Цвет:", self.btn_color)

        self.btn_outline = QPushButton()
        self.btn_outline.clicked.connect(lambda: self._pick_color("outline"))
        form.addRow("Обводка:", self.btn_outline)

        self.sld_opacity = QSlider(Qt.Orientation.Horizontal)
        self.sld_opacity.setRange(10, 100)
        form.addRow("Прозрачность:", self.sld_opacity)

        self.spn_size = self._spin(0, 500); form.addRow("Длина лучей:", self.spn_size)
        self.spn_thickness = self._spin(1, 100); form.addRow("Толщина лучей:", self.spn_thickness)
        self.spn_gap = self._spin(0, 500); form.addRow("Отступ от центра:", self.spn_gap)
        self.spn_dot = self._spin(0, 100); form.addRow("Размер точки:", self.spn_dot)
        self.spn_outline = self._spin(0, 50); form.addRow("Толщина обводки:", self.spn_outline)
        self.spn_radius = self._spin(0, 500); form.addRow("Радиус круга:", self.spn_radius)
        self.spn_circle_th = self._spin(1, 100); form.addRow("Толщина круга:", self.spn_circle_th)

        self.spn_offset_x = self._spin(OFFSET_MIN, OFFSET_MAX)
        form.addRow("Смещение X (px):", self.spn_offset_x)
        self.spn_offset_y = self._spin(OFFSET_MIN, OFFSET_MAX)
        form.addRow("Смещение Y (px):", self.spn_offset_y)

        btn_reset_offset = QPushButton("Сбросить смещение")
        btn_reset_offset.clicked.connect(self._reset_offset)
        form.addRow("", btn_reset_offset)

        self.cmb_monitor = QComboBox()
        form.addRow("Монитор:", self.cmb_monitor)

        lay_x.addWidget(box)

        self.preview = PreviewWidget()
        lay_x.addWidget(self.preview, 1)
        tabs.addTab(tab_x, "Прицел")

        # ---------------- вкладка «Хоткеи»
        tab_h = QWidget()
        lay_h = QGridLayout(tab_h)
        row = 0
        for action, title in HOTKEY_ACTIONS:
            lay_h.addWidget(QLabel(title), row, 0)
            btn = KeyCaptureButton("")
            self.hotkey_buttons[action] = btn
            btn.captured.connect(
                lambda combo, a=action: self._on_hotkey_captured(a, combo))
            lay_h.addWidget(btn, row, 1)
            row += 1

        hint = "Кликните кнопку и нажмите комбинацию клавиш.\n" \
               "Esc — отмена. Изменения хоткеев применяются сразу,\n" \
               "но не забудьте сохранить профиль."
        if keyboard is None:
            hint = "pynput не установлен — настройка хоткеев недоступна.\n" \
                   "Установите: pip install pynput"
            for btn in self.hotkey_buttons.values():
                btn.setEnabled(False)
        lay_h.addWidget(QLabel(hint), row, 0, 1, 2)
        tabs.addTab(tab_h, "Хоткеи")

        # ---------------- вкладка «Профили»
        tab_p = QWidget()
        lay_p = QVBoxLayout(tab_p)

        h1 = QHBoxLayout()
        h1.addWidget(QLabel("Профиль:"))
        self.cmb_profiles = QComboBox()
        h1.addWidget(self.cmb_profiles, 1)
        btn_refresh = QPushButton("Обновить")
        btn_refresh.clicked.connect(lambda: self.refresh_profiles())
        h1.addWidget(btn_refresh)
        lay_p.addLayout(h1)

        h2 = QHBoxLayout()
        btn_load = QPushButton("Загрузить")
        btn_load.clicked.connect(self.on_load_profile)
        btn_save_sel = QPushButton("Сохранить в выбранный")
        btn_save_sel.clicked.connect(self.on_save_selected)
        btn_saveas = QPushButton("Сохранить как / новый")
        btn_saveas.clicked.connect(self.on_save_as)
        btn_del = QPushButton("Удалить")
        btn_del.clicked.connect(self.on_delete_profile)
        h2.addWidget(btn_load)
        h2.addWidget(btn_save_sel)
        h2.addWidget(btn_saveas)
        h2.addWidget(btn_del)
        lay_p.addLayout(h2)

        self.lbl_active = QLabel()
        lay_p.addWidget(self.lbl_active)
        lay_p.addStretch()
        tabs.addTab(tab_p, "Профили")

        # ---------------- нижние кнопки
        bottom = QHBoxLayout()
        bottom.addStretch()
        btn_save = QPushButton("Сохранить профиль")
        btn_save.clicked.connect(self.on_save_active)
        btn_close = QPushButton("Закрыть")
        btn_close.clicked.connect(self.close)
        bottom.addWidget(btn_save)
        bottom.addWidget(btn_close)
        root.addLayout(bottom)

        # ---------------- сигналы изменений
        self.chk_visible.toggled.connect(self.on_change)
        self.cmb_style.currentIndexChanged.connect(self.on_change)
        self.cmb_monitor.currentIndexChanged.connect(self.on_change)
        self.sld_opacity.valueChanged.connect(self.on_change)
        for w in (self.spn_size, self.spn_thickness, self.spn_gap,
                  self.spn_dot, self.spn_outline, self.spn_radius,
                  self.spn_circle_th, self.spn_offset_x, self.spn_offset_y):
            w.valueChanged.connect(self.on_change)

        self.load_from_cfg(self.controller.cfg)

    # ---------------- вспомогательные

    @staticmethod
    def _spin(min_v: int, max_v: int) -> QSpinBox:
        s = QSpinBox()
        s.setRange(min_v, max_v)
        return s

    def closeEvent(self, event) -> None:
        event.ignore()
        self.hide()

    def _reset_offset(self) -> None:
        self.spn_offset_x.setValue(0)
        self.spn_offset_y.setValue(0)

    def _update_color_buttons(self) -> None:
        self.btn_color.setStyleSheet(
            f"background-color: {self._color}; min-height: 22px;")
        self.btn_outline.setStyleSheet(
            f"background-color: {self._outline_color}; min-height: 22px;")

    def _pick_color(self, which: str) -> None:
        initial = QColor(self._color if which == "color" else self._outline_color)
        c = QColorDialog.getColor(initial, self)
        if not c.isValid():
            return
        if which == "color":
            self._color = c.name()
        else:
            self._outline_color = c.name()
        self._update_color_buttons()
        self.on_change()

    # ---------------- сборка / применение

    def collect_cfg(self) -> dict:
        cfg = deepcopy(self.controller.cfg)
        cfg["visible"] = self.chk_visible.isChecked()
        cfg["style"] = self.cmb_style.currentData()
        cfg["color"] = self._color
        cfg["outline_color"] = self._outline_color
        cfg["opacity"] = self.sld_opacity.value() / 100.0
        cfg["size"] = self.spn_size.value()
        cfg["thickness"] = self.spn_thickness.value()
        cfg["gap"] = self.spn_gap.value()
        cfg["dot_size"] = self.spn_dot.value()
        cfg["outline_width"] = self.spn_outline.value()
        cfg["circle_radius"] = self.spn_radius.value()
        cfg["circle_thickness"] = self.spn_circle_th.value()
        cfg["offset_x"] = self.spn_offset_x.value()
        cfg["offset_y"] = self.spn_offset_y.value()
        cfg["monitor"] = self.cmb_monitor.currentData()
        cfg["hotkeys"] = {a: b._combo for a, b in self.hotkey_buttons.items()}
        return cfg

    def on_change(self, *_args) -> None:
        if self._loading:
            return
        cfg = self.collect_cfg()
        self.preview.set_cfg(cfg)
        self.controller.live_apply(cfg)

    def load_from_cfg(self, cfg: dict) -> None:
        self._loading = True
        try:
            self.chk_visible.setChecked(bool(cfg.get("visible", True)))

            i = self.cmb_style.findData(cfg.get("style", "cross"))
            self.cmb_style.setCurrentIndex(max(0, i))

            self._color = cfg.get("color", "#00FF00")
            self._outline_color = cfg.get("outline_color", "#000000")
            self._update_color_buttons()

            self.sld_opacity.setValue(int(float(cfg.get("opacity", 1.0)) * 100))
            self.spn_size.setValue(int(cfg.get("size", 10)))
            self.spn_thickness.setValue(int(cfg.get("thickness", 2)))
            self.spn_gap.setValue(int(cfg.get("gap", 5)))
            self.spn_dot.setValue(int(cfg.get("dot_size", 3)))
            self.spn_outline.setValue(int(cfg.get("outline_width", 1)))
            self.spn_radius.setValue(int(cfg.get("circle_radius", 10)))
            self.spn_circle_th.setValue(int(cfg.get("circle_thickness", 2)))
            self.spn_offset_x.setValue(int(cfg.get("offset_x", 0)))
            self.spn_offset_y.setValue(int(cfg.get("offset_y", 0)))

            self._fill_monitors(cfg.get("monitor", "primary"))

            for action, btn in self.hotkey_buttons.items():
                btn.set_combo(cfg.get("hotkeys", {}).get(action, ""))

            self.refresh_profiles()
        finally:
            self._loading = False
        self.preview.set_cfg(cfg)

    def _fill_monitors(self, current) -> None:
        self.cmb_monitor.clear()
        self.cmb_monitor.addItem("Основной монитор", "primary")
        for i, scr in enumerate(self.controller.app.screens()):
            g = scr.geometry()
            self.cmb_monitor.addItem(
                f"Монитор {i} ({scr.name()}) {g.width()}x{g.height()}", i)
        idx = 0
        for i in range(self.cmb_monitor.count()):
            if self.cmb_monitor.itemData(i) == current:
                idx = i
        self.cmb_monitor.setCurrentIndex(idx)

    # ---------------- хоткеи

    def _on_hotkey_captured(self, action: str, combo: str) -> None:
        if not combo:
            return
        self.controller.cfg["hotkeys"][action] = combo
        self.controller.restart_hotkeys()

    # ---------------- профили

    def refresh_profiles(self) -> None:
        self.cmb_profiles.clear()
        for name in list_profiles():
            self.cmb_profiles.addItem(name)
        i = self.cmb_profiles.findText(self.controller.active_profile)
        if i >= 0:
            self.cmb_profiles.setCurrentIndex(i)
        self.lbl_active.setText(
            f"Активный профиль: {self.controller.active_profile}")

    def on_load_profile(self) -> None:
        name = self.cmb_profiles.currentText()
        if not name:
            return
        self.controller.load_profile(name)
        self.load_from_cfg(self.controller.cfg)

    def on_save_active(self) -> None:
        cfg = self.collect_cfg()
        self.controller.cfg = cfg
        self.controller.save_active()
        self.refresh_profiles()

    def on_save_selected(self) -> None:
        name = self.cmb_profiles.currentText()
        if not name:
            return
        write_profile(name, self.collect_cfg())
        self.refresh_profiles()

    def on_save_as(self) -> None:
        name, ok = QInputDialog.getText(self, "Новый профиль", "Имя профиля:")
        if not ok or not name.strip():
            return
        name = name.strip()
        cfg = self.collect_cfg()
        write_profile(name, cfg)
        self.controller.active_profile = name
        self.controller.cfg = cfg
        set_active_name(name)
        self.refresh_profiles()

    def on_delete_profile(self) -> None:
        name = self.cmb_profiles.currentText()
        if not name:
            return
        if len(list_profiles()) <= 1:
            QMessageBox.warning(self, "Удаление", "Нельзя удалить единственный профиль.")
            return
        ret = QMessageBox.question(
            self, "Удаление", f"Удалить профиль '{name}'?")
        if ret != QMessageBox.StandardButton.Yes:
            return
        try:
            profile_path(name).unlink()
        except Exception as exc:
            print(f"Ошибка удаления: {exc}")
        if self.controller.active_profile == name:
            remaining = list_profiles()
            if remaining:
                self.controller.load_profile(remaining[0])
        self.refresh_profiles()
        self.load_from_cfg(self.controller.cfg)


# ---------------------------------------------------------------- контроллер

def make_icon() -> QIcon:
    px = QPixmap(64, 64)
    px.fill(Qt.GlobalColor.transparent)
    p = QPainter(px)
    pen = QPen(QColor("#00FF00"))
    pen.setWidth(6)
    p.setPen(pen)
    p.drawLine(32, 6, 32, 26)
    p.drawLine(32, 38, 32, 58)
    p.drawLine(6, 32, 26, 32)
    p.drawLine(38, 32, 58, 32)
    p.end()
    return QIcon(px)


class AppController:
    def __init__(self, app: QApplication,
                 profile_name: str | None = None,
                 open_settings: bool = True) -> None:
        ensure_dirs()
        self.app = app
        self.bridge = HotkeyBridge()
        self.bridge.triggered.connect(self.on_hotkey)
        self.listener = None
        self.overlays: list[CrosshairOverlay] = []
        self.settings: SettingsWindow | None = None

        self.active_profile = profile_name or get_active_name()
        if not profile_path(self.active_profile).exists():
            write_profile(self.active_profile, deepcopy(DEFAULT_CONFIG))
        self.cfg = read_profile(self.active_profile)
        set_active_name(self.active_profile)

        self.create_overlays()
        self.start_hotkeys()
        self.tray = self._build_tray()

        # Периодически подтверждаем top-most: некоторые игры/приложения
        # пытаются опустить чужие окна под себя.
        self.topmost_timer = QTimer()
        self.topmost_timer.timeout.connect(self._reassert_topmost)
        self.topmost_timer.start(1000)

        if open_settings:
            self.open_settings()

    # ---------------- оверлеи

    def selected_geometry(self) -> QRect:
        screens = self.app.screens()
        if not screens:
            return QRect(0, 0, 800, 600)
        monitor = self.cfg.get("monitor", "primary")
        if isinstance(monitor, int) and 0 <= monitor < len(screens):
            screen = screens[monitor]
        else:
            screen = self.app.primaryScreen() or screens[0]
        return screen.geometry()

    def create_overlays(self) -> None:
        for o in self.overlays:
            o.close()
        self.overlays.clear()
        overlay = CrosshairOverlay(self.selected_geometry())
        overlay.apply_config(self.cfg)
        self.overlays.append(overlay)

    def apply_all(self) -> None:
        for o in self.overlays:
            o.apply_config(self.cfg)

    def live_apply(self, cfg: dict) -> None:
        old_monitor = self.cfg.get("monitor")
        self.cfg = cfg
        self.apply_all()
        if cfg.get("monitor") != old_monitor:
            self.create_overlays()

    def _reassert_topmost(self) -> None:
        for o in self.overlays:
            if o.isVisible():
                force_topmost(int(o.winId()))

    # ---------------- профили

    def save_active(self) -> None:
        write_profile(self.active_profile, self.cfg)

    def load_profile(self, name: str) -> None:
        self.active_profile = name
        set_active_name(name)
        self.cfg = read_profile(name)
        self.create_overlays()
        self.restart_hotkeys()

    # ---------------- хоткеи

    def start_hotkeys(self) -> None:
        self.stop_hotkeys()
        if keyboard is None:
            return
        mapping = {}
        for action, combo in self.cfg.get("hotkeys", {}).items():
            if not combo:
                continue
            mapping[str(combo)] = lambda a=action: self.bridge.triggered.emit(a)
        if not mapping:
            return
        try:
            self.listener = keyboard.GlobalHotKeys(mapping)
            self.listener.daemon = True
            self.listener.start()
        except Exception as exc:
            print(f"Не удалось запустить хоткеи: {exc}")

    def stop_hotkeys(self) -> None:
        if self.listener is not None:
            try:
                self.listener.stop()
            except Exception:
                pass
            self.listener = None

    def restart_hotkeys(self) -> None:
        self.start_hotkeys()

    def on_hotkey(self, action: str) -> None:
        action = action.lower().strip()

        if action == "toggle":
            self.toggle_visible()
        elif action == "open_settings":
            self.open_settings()
        elif action == "next_style":
            self._cycle("style", STYLES)
        elif action == "next_color":
            self._cycle("color", COLOR_CYCLE)
        elif action == "exit":
            self.quit()

    def _cycle(self, key: str, values: list[str]) -> None:
        current = self.cfg.get(key)
        try:
            idx = values.index(current)
        except ValueError:
            idx = -1
        self.cfg[key] = values[(idx + 1) % len(values)]
        self.apply_all()
        if self.settings is not None:
            self.settings.load_from_cfg(self.cfg)

    def toggle_visible(self) -> None:
        for o in self.overlays:
            if o.isVisible():
                o.hide()
            else:
                o.show()

    # ---------------- настройки / трей

    def open_settings(self) -> None:
        if self.settings is None:
            self.settings = SettingsWindow(self)
        else:
            self.settings.load_from_cfg(self.cfg)
        self.settings.show()
        self.settings.raise_()
        self.settings.activateWindow()

    def _build_tray(self):
        if not QSystemTrayIcon.isSystemTrayAvailable():
            return None
        tray = QSystemTrayIcon(make_icon())
        menu = QMenu()
        act_settings = menu.addAction("Настройки")
        act_toggle = menu.addAction("Показать/скрыть прицел")
        menu.addSeparator()
        act_quit = menu.addAction("Выход")
        act_settings.triggered.connect(self.open_settings)
        act_toggle.triggered.connect(self.toggle_visible)
        act_quit.triggered.connect(self.quit)
        tray.setContextMenu(menu)
        tray.setToolTip(APP_NAME)
        tray.show()
        return tray

    def quit(self) -> None:
        self.stop_hotkeys()
        if self.tray is not None:
            self.tray.hide()
        self.app.quit()


# ---------------------------------------------------------------- запуск

def enable_high_dpi_windows() -> None:
    if sys.platform.startswith("win"):
        try:
            ctypes.windll.shcore.SetProcessDpiAwareness(2)
        except Exception:
            pass


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="OpenCrosshair — открытый оверлей-прицел.")
    parser.add_argument("--profile", default=None,
                        help="Имя профиля из папки profiles/.")
    parser.add_argument("--no-settings", action="store_true",
                        help="НЕ открывать окно настроек при запуске.")
    parser.add_argument("--list-monitors", action="store_true",
                        help="Показать список мониторов и выйти.")
    return parser.parse_args()


def main() -> None:
    enable_high_dpi_windows()
    args = parse_args()

    app = QApplication(sys.argv)
    app.setApplicationName(APP_NAME)
    app.setQuitOnLastWindowClosed(False)
    app.setWindowIcon(make_icon())

    if args.list_monitors:
        for i, scr in enumerate(app.screens()):
            g = scr.geometry()
            print(f"{i}: {scr.name()} {g.width()}x{g.height()} at {g.x()},{g.y()}")
        return

    controller = AppController(
        app,
        profile_name=args.profile,
        open_settings=not args.no_settings,
    )

    print("OpenCrosshair запущен.")
    print(f"Активный профиль: {controller.active_profile}")
    print(f"Хоткеи: {controller.cfg.get('hotkeys', {})}")

    try:
        sys.exit(app.exec())
    finally:
        controller.stop_hotkeys()


if __name__ == "__main__":
    main()