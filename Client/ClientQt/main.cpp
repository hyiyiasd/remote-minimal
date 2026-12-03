#include "MainWindow.h"
#include <QApplication>
#include <QFont>
#include <QIcon>

int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    application.setOrganizationName(QStringLiteral("RemoteMinimal"));
    application.setApplicationName(QStringLiteral("ClientQt"));
    application.setWindowIcon(QIcon(QStringLiteral(":/icons/app.ico")));
    application.setStyle(QStringLiteral("Fusion"));
    application.setFont(QFont(QStringLiteral("Microsoft YaHei UI"), 10));
    application.setStyleSheet(QStringLiteral(R"(
        QWidget { color:#152623; background:#fdfefe; }
        QWidget#sidebar { background:#f2f6f5; border-right:1px solid #dce7e3; }
        QWidget#sidebar QLabel, QListWidget#deviceList { background:#f2f6f5; border:0; }
        QLabel#sectionLabel, QLabel#connectionResult { font-weight:600; }
        QLabel#deviceName { font-size:24px; font-weight:650; }
        QLabel#endpoint, QLabel#deviceCount, QLabel#testNote { color:#546967; }
        QLabel#endpoint { font-family:Consolas,'Microsoft YaHei UI'; font-size:12px; }
        QLabel#deviceCount, QLabel#testNote { font-size:12px; }
        QWidget#monitorTitleBar, QWidget#monitorTitleBar QWidget { background:#eef4f2; }
        QLabel#monitorCaption { font-weight:650; }
        QLabel#monitorStatus, QLabel#monitorFps, QLabel#monitorStreamSize { color:#546967; font-size:12px; }
        QToolButton[captionControl="true"] { background:transparent; border:0; font-size:16px; }
        QToolButton[captionControl="true"]:hover { background:#deebe7; }
        QToolButton#closeMonitor:hover { background:#b62b39; color:white; }
        QToolButton[captionControl="true"]:focus, QToolButton[captionAction="true"]:focus { border:1px solid #176048; }
        QToolButton[captionAction="true"], QPushButton[captionAction="true"] { min-height:25px;
            padding:2px 10px; border:1px solid transparent; border-radius:4px; }
        QToolButton[captionAction="true"]:hover, QPushButton[captionAction="true"]:hover { background:#deebe7; }
        QPushButton { min-height:29px; padding:5px 13px; border:1px solid #dce7e3;
                      border-radius:8px; background:#fdfefe; font-weight:600; }
        QPushButton:hover { background:#e9f1ee; }
        QPushButton:focus { border:1px solid #176048; }
        QPushButton:disabled { color:#657772; background:#f2f6f5; }
        QPushButton#addDevice { text-align:left; color:#176048; border:1px dashed #b8d0c7; }
        QPushButton#watchLocal { text-align:left; color:#176048; background:#dcefe8; }
        QPushButton#watchLocal:hover { background:#cde7db; }
        QWidget#deviceActions { border:1px solid #dce7e3; border-radius:8px; background:#f1f6f4; }
        QFrame#actionDivider { border:0; background:#dce7e3; }
        QPushButton[deviceAction="true"] { border:1px solid transparent; padding:4px 8px; background:transparent; }
        QPushButton[deviceAction="true"]:hover { background:#e0eee9; }
        QPushButton[deviceAction="true"]:focus { border-color:#176048; }
        QPushButton[deviceAction="true"]:disabled { color:#657772; background:transparent; }
        QPushButton[primary="true"] { background:#176048; color:white; border-color:#176048; }
        QPushButton[primary="true"]:hover { background:#21765a; }
        QPushButton[primary="true"]:focus { border-color:#72c9a7; }
        QPushButton[primary="true"]:disabled { color:#52645e; background:#dce7e3; border-color:#dce7e3; }
        QLineEdit,QSpinBox { min-height:26px; padding:5px 8px; background:#f2f6f5;
                             border:1px solid #dce7e3; border-radius:7px; }
        QLineEdit:focus,QSpinBox:focus { border-color:#176048; }
    )"));
    MainWindow window;
    window.show();
    return application.exec();
}
