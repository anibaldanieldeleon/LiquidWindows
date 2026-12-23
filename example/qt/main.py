"""Qt with glass: WA_TranslucentBackground. pip install PySide6-Essentials"""
import sys
from pathlib import Path

from PySide6.QtCore import Qt
from PySide6.QtGui import QColor, QPainter
from PySide6.QtWidgets import QApplication, QLabel, QPushButton, QVBoxLayout, QWidget

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "bindings"))
import liquidwindows


class Window(QWidget):
    def __init__(self):
        super().__init__(None, Qt.WindowType.FramelessWindowHint)
        self.setAttribute(Qt.WidgetAttribute.WA_TranslucentBackground)
        self.setWindowTitle("LiquidWindows in Qt")
        self.setGeometry(300, 300, 440, 200)
        self.setStyleSheet("QLabel{color:white;font:600 21pt 'Segoe UI'} QPushButton{background:white;color:black;border-radius:8px}")
        layout = QVBoxLayout(self)
        layout.setContentsMargins(24, 24, 24, 24)
        layout.addWidget(QLabel("Qt"))
        button = QPushButton("A real button")
        button.setFixedSize(140, 36)
        layout.addWidget(button)
        layout.addStretch()
        self.glass = liquidwindows.attach(int(self.winId()), corner_radius=20)

    def paintEvent(self, event):
        QPainter(self).fillRect(self.rect(), QColor(0, 0, 0, 1))  # alpha 1, so clicks still land on the window

    def mousePressEvent(self, event):
        self.windowHandle().startSystemMove()

    def keyPressEvent(self, event):
        if event.key() == Qt.Key.Key_Escape:
            self.close()


app = QApplication(sys.argv)
window = Window()
window.show()
sys.exit(app.exec())
