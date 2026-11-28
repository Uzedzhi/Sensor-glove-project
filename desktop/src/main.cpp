#include <QApplication>
#include <QCommandLineParser>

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

    Application window(parser.value("config"), parser.isSet("dry-run"));
    window.ConnectGlove();
    window.show();
    return app.exec();
}
