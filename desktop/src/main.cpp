#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QLockFile>
#include <QStandardPaths>

#include <cstdio>

#include "application.hpp"
    
int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName("glove-workbench");

    QCommandLineParser parser;
    parser.setApplicationDescription("Инженерное приложение сенсорной перчатки");
    parser.addHelpOption();
    parser.addOption({"dry-run", "Показывать результат без системного ввода мыши"});
    parser.addOption({"config", "Путь JSON-профиля", "path", ProfilePath()});
    parser.process(app);

    // Две копии одновременно переподключаются к одной перчатке.
    const QDir runtime(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation));
    QLockFile lock(runtime.filePath("glove-workbench.lock"));
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) {
        std::fputs("Glove Workbench уже запущен или не удалось открыть файл блокировки\n", stderr);
        return 1;
    }

    Application window(parser.value("config"), parser.isSet("dry-run"));
    window.ConnectGlove();
    window.show();
    return app.exec();
}
