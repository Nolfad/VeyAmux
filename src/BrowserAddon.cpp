#include "BrowserAddon.h"
#include "Download.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>

namespace browseraddon {
namespace {

constexpr const char* kUrl = "https://github.com/ungoogled-software/ungoogled-chromium-portablelinux/releases/download/"
                             "154.0.8037.57-1/ungoogled-chromium-154.0.8037.57-1-x86_64_linux.tar.xz";
// the release asset's SHA-256, as GitHub lists it for that release
constexpr const char* kSha256 = "6e681de3d74bfb114ddd557a2366aaef6647c0975efc1e4562c05fbe0813a3d4";
constexpr const char* kTop = "ungoogled-chromium-154.0.8037.57-1-x86_64_linux";
constexpr qint64 kMaxBytes = 320ll * 1024 * 1024;

QString baseDir() { return QDir::homePath() + "/.local/share/VeyAmux/xcloud"; }
QString target() { return baseDir() + "/chromium-" + kVersion; }

} // namespace

QString chromePath() {
    const QString env = qEnvironmentVariable("VEYAMUX_XCLOUD_CHROME");
    if (!env.isEmpty()) return QFileInfo(env).isExecutable() ? env : QString();
    const QString p = target() + "/chrome";
    return QFileInfo(p).isExecutable() && QFileInfo::exists(target() + "/.complete") ? p : QString();
}

InstallResult install(const std::function<void(int)>& progress) {
    InstallResult r;
    QDir().mkpath(baseDir());   // (first: the temporary folder below cannot be made in a folder that is not there yet)
    QTemporaryDir tmp(baseDir() + "/.download-XXXXXX");   // on the same disk as the target (the browser is large)
    if (!tmp.isValid()) { r.message = "Cannot create a temporary folder"; return r; }
    const QString archive = tmp.filePath("chromium.tar.xz");
    QString error;
    if (!veyamux::httpsDownload(QString::fromLatin1(kUrl), archive, kMaxBytes, progress, error)) {
        r.message = "Download failed (" + QString(kUrl) + "): " + error;
        return r;
    }
    if (veyamux::fileSha256(archive) != QLatin1String(kSha256)) {
        r.message = "The downloaded file does not match the expected checksum, so it was not installed";
        return r;
    }
    // only entries under its one folder
    QProcess list;
    list.start("tar", {"-tJf", archive});
    if (!list.waitForFinished(180000) || list.exitCode() != 0) { r.message = "tar could not read the archive"; return r; }
    for (QString e : QString::fromUtf8(list.readAllStandardOutput()).split('\n', Qt::SkipEmptyParts)) {
        while (e.startsWith("./")) e = e.mid(2);
        const QStringList parts = e.split('/', Qt::SkipEmptyParts);
        if (e.startsWith('/') || parts.contains("..") || parts.isEmpty() || parts.first() != kTop) { r.message = "unexpected file in the archive: " + e; return r; }
    }
    QProcess tar;
    tar.start("tar", {"-xJf", archive, "-C", tmp.path(), "--no-same-owner"});
    if (!tar.waitForFinished(600000) || tar.exitCode() != 0) { r.message = "Unpacking failed: " + QString::fromUtf8(tar.readAllStandardError()); return r; }
    QDir(target()).removeRecursively();
    if (!QDir().rename(tmp.filePath(kTop), target())) { r.message = "Cannot write " + target(); return r; }
    QFile done(target() + "/.complete");
    done.open(QIODevice::WriteOnly);
    // older versions are removed (a browser is about 400 MB unpacked)
    for (const QString& d : QDir(baseDir()).entryList({"chromium-*"}, QDir::Dirs))
        if (baseDir() + "/" + d != target()) QDir(baseDir() + "/" + d).removeRecursively();
    r.ok = true;
    r.message = "The browser for Xbox Cloud was installed into " + target();
    return r;
}

} // namespace browseraddon
