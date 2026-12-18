#include <QApplication>

#include "AppController.h"
#include "AppIcon.h"
#include "PasscodeLock.h"
#include "MainWindow.h"
#include "PgDriver.h"
#include "SingleInstance.h"
#include "SqlViewer.h"
#include "Version.h"
#include "WelcomeWindow.h"
#include "uikit/Theme.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <shobjidl.h>
#endif

int main(int argc, char* argv[]) {
#ifdef Q_OS_WIN
    // Set before any window so the taskbar groups under Rowan.
    SetCurrentProcessExplicitAppUserModelID(L"JeffreyFrederick.Rowan");
#endif

    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("Rowan"));
    QApplication::setApplicationName(QStringLiteral("Rowan"));
    QApplication::setApplicationVersion(QStringLiteral(ROWAN_VERSION));
    QApplication::setWindowIcon(appIcon());
    app.setProperty("clientLibrary", QStringLiteral("libpq ") + rowan::PgDriver::clientVersion());

    // Already running: that copy opens what this launch was given, and comes forward.
    const QStringList args = app.arguments().mid(1);
    if (SingleInstance::sendToRunning(args)) return 0;

    uikit::Theme::instance().install(app);

    const rowan::Session::DriverFactory driver = [] { return std::make_shared<rowan::PgDriver>(); };

    AppController controller(driver);
    SingleInstance instance([&controller](const QStringList& later) { controller.activate(later); });
    // With a passcode on, every window opens covered until it's typed.
    PasscodeLock::instance().lockIfEnabled();
    // rowan "postgresql://user@host/db?table=orders" opens straight into it.
    QString url;
    QStringList sqlFiles;
    for (const QString& arg : args) {
        if (arg.startsWith(QLatin1String("postgres"), Qt::CaseInsensitive)) url = arg;
        else if (arg.endsWith(QLatin1String(".sql"), Qt::CaseInsensitive)) sqlFiles.append(arg);
    }
    // rowan report.sql opens the file in the SQL Viewer, without a connection.
    if (!sqlFiles.isEmpty() && url.isEmpty()) {
        for (const QString& file : std::as_const(sqlFiles)) SqlViewer::open(file);
        return app.exec();
    }
    controller.start(url);

    return app.exec();
}
