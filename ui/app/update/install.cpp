module;

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

#include <utility>

module genycaster.ui.update.install;

namespace genycaster::ui::update {
namespace {

[[nodiscard]] bool launchSystemInstaller(const QString& package)
{
    return QDesktopServices::openUrl(QUrl::fromLocalFile(package));
}

#if defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
[[nodiscard]] bool launchSupervisedScript(
    const QString& resource, const QString& package, const QString& target,
    const QString& digest)
{
    const QString updates = QStandardPaths::writableLocation(
        QStandardPaths::AppLocalDataLocation) + QStringLiteral("/updates");
    if (!QDir{}.mkpath(updates)) return false;

    QFile bundled{resource};
    if (!bundled.open(QIODevice::ReadOnly)) return false;
    const QByteArray script = bundled.readAll();
    if (script.isEmpty() || script.size() > 16 * 1024) return false;

    // Script contents come only from the compiled Qt resource, never from
    // GitHub metadata or a release archive. QSaveFile avoids partial writes.
    const QString helper = QDir{updates}.filePath(
        QStringLiteral("genycaster-install-helper.sh"));
    QSaveFile output{helper};
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate)
        || output.write(script) != script.size() || !output.commit()) {
        return false;
    }
    QFile::setPermissions(helper, QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    // The helper is an independent /bin/sh process. It waits for GenyCaster
    // to exit before replacing a program, and verifies the digest again.
    // Pass all paths as argv (never via shell command string interpolation).
    QProcess process;
    process.setProgram(QStringLiteral("/bin/sh"));
    process.setArguments({helper, QString::number(QCoreApplication::applicationPid()),
                          package, target, digest});
    process.setWorkingDirectory(updates);
#if defined(Q_OS_LINUX)
    // A detached helper outlives the old AppImage mount. Do not resolve
    // system tools or the next application against that mount.
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto* key : {"APPIMAGE", "APPDIR", "ARGV0", "OWD", "LD_LIBRARY_PATH",
                           "LD_PRELOAD", "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH",
                           "QML_IMPORT_PATH", "QML2_IMPORT_PATH", "QTWEBENGINEPROCESS_PATH",
                           "QTWEBENGINE_RESOURCES_PATH", "QTWEBENGINE_LOCALES_PATH"}) {
        environment.remove(QString::fromLatin1(key));
    }
    process.setProcessEnvironment(environment);
#endif
    return process.startDetached();
}
#endif

} // namespace

InstallMode launchVerifiedUpdate(
    const QString& verifiedPackage, const QString& expectedSha256,
    QString* errorDetail)
{
    const auto fail = [errorDetail](QString error) {
        if (errorDetail) *errorDetail = std::move(error);
        return InstallMode::Unsupported;
    };
    const QFileInfo package{verifiedPackage};
    if (!package.isAbsolute() || !package.isFile() || package.isSymLink()) {
        return fail(QStringLiteral("Invalid update package path"));
    }

#if defined(Q_OS_WIN)
    if (!package.fileName().endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) {
        return fail(QStringLiteral("Windows requires the NSIS installer"));
    }
    return launchSystemInstaller(verifiedPackage)
        ? InstallMode::SystemInstaller
        : fail(QStringLiteral("Could not launch Windows installer"));
#elif defined(Q_OS_MACOS)
    if (!package.fileName().endsWith(QStringLiteral(".dmg"), Qt::CaseInsensitive)) {
        return fail(QStringLiteral("macOS requires a DMG package"));
    }
    const QString target = QDir::cleanPath(
        QCoreApplication::applicationDirPath() + QStringLiteral("/../.."));
    const QFileInfo current{target};
    const QFileInfo folder{current.absolutePath()};
    // Persistent self-signed releases must be checked against the release
    // certificate even when the existing installation needs a manual migration.
    // The helper preserves Gatekeeper and hands off to Finder when replacement
    // is not permitted. Historical ad-hoc packages are manual only.
    const bool selfSigned = package.fileName().endsWith(
        QStringLiteral("-selfsigned-UNNOTARIZED.dmg"), Qt::CaseInsensitive);
    const bool adHoc = package.fileName().endsWith(
        QStringLiteral("-adhoc-UNNOTARIZED.dmg"), Qt::CaseInsensitive);
    const bool normalBundle = current.fileName() == QStringLiteral("Genycaster.app")
        && current.isDir() && !current.isSymLink();
    if (selfSigned || (!adHoc && normalBundle && folder.isWritable())) {
        if (!normalBundle) {
            return fail(QStringLiteral("Install the verified DMG from the release page"));
        }
        if (launchSupervisedScript(QStringLiteral(":/genycaster/update/macos.sh"),
                                   verifiedPackage, target, expectedSha256)) {
            return InstallMode::Supervised;
        }
        return fail(QStringLiteral("Could not start the verified macOS update helper"));
    }
    return launchSystemInstaller(verifiedPackage)
        ? InstallMode::SystemInstaller
        : fail(QStringLiteral("Could not open macOS DMG"));
#elif defined(Q_OS_LINUX) && !defined(Q_OS_WASM)
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    const QFileInfo current{appImage};
    const QFileInfo folder{current.absolutePath()};
    if (package.fileName().endsWith(QStringLiteral(".AppImage"), Qt::CaseSensitive)
        && current.isAbsolute() && current.isFile() && !current.isSymLink()
        && current.isWritable() && folder.isWritable()
        && launchSupervisedScript(
            QStringLiteral(":/genycaster/update/appimage.sh"),
            verifiedPackage, current.absoluteFilePath(), expectedSha256)) {
        return InstallMode::Supervised;
    }
    // DEB/NixOS/system-managed applications must be updated by their package
    // manager. Never overwrite files under /usr or mutate the Nix store.
    return launchSystemInstaller(verifiedPackage)
        ? InstallMode::SystemInstaller
        : fail(QStringLiteral("No compatible Linux package installer"));
#elif defined(Q_OS_ANDROID)
    // Qt uses Android FileProvider for local file URLs. Android's
    // Package Installer enforces certificate matching and user consent.
    if (!package.fileName().endsWith(QStringLiteral(".apk"), Qt::CaseInsensitive)) {
        return fail(QStringLiteral("Android requires an APK"));
    }
    return launchSystemInstaller(verifiedPackage)
        ? InstallMode::SystemInstaller
        : fail(QStringLiteral("Could not invoke Android Package Installer"));
#else
    Q_UNUSED(expectedSha256);
    return fail(QStringLiteral("Use the system's approved update channel"));
#endif
}
} // namespace genycaster::ui::update
