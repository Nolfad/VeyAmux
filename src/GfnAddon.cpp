#include "GfnAddon.h"
#include "Download.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

namespace gfnaddon {
namespace {

constexpr const char* kUrl = "https://github.com/8BiTw0LF/VeyAmux/releases/download/opennow-addon-1/veyamux-opennow-1.tar.gz";
// the add-on's release opennow-addon-1 (built by the opennow-addon workflow from OpenNOW v1.0.6, commit 8e7fcec of this
// repository), its SHA-256 as GitHub lists it
constexpr const char* kSha256 = "29ed9dd834e912712e8739bf026b0ae429a5217974d5ebed73cb6f210865d22d";
constexpr qint64 kMaxBytes = 160ll * 1024 * 1024;

QString baseDir() { return QDir::homePath() + "/.local/share/VeyAmux/opennow"; }

// every file the manifest lists, with the right SHA-256; full = hash them (install), else only check they exist
bool matchesManifest(const QString& dir, bool full, QString* error = nullptr) {
    QFile mf(dir + "/manifest.json");
    if (!mf.open(QIODevice::ReadOnly)) { if (error) *error = "manifest.json is missing"; return false; }
    const QJsonObject m = QJsonDocument::fromJson(mf.readAll()).object();
    const QJsonObject files = m.value("files").toObject();
    if (m.value("name").toString() != "veyamux-opennow" || files.isEmpty()) { if (error) *error = "not the VeyAmux GeForce NOW add-on"; return false; }
    for (auto it = files.begin(); it != files.end(); ++it) {
        const QString f = it.key();
        if (f.contains('/') || f.startsWith('.')) { if (error) *error = "unexpected file " + f; return false; }
        const QString p = dir + "/" + f;
        if (!QFileInfo::exists(p)) { if (error) *error = f + " is missing"; return false; }
        if (full && veyamux::fileSha256(p) != it.value().toString()) { if (error) *error = f + " does not match its checksum"; return false; }
    }
    return true;
}

} // namespace

QString installedDir() {
    const QString env = qEnvironmentVariable("VEYAMUX_OPENNOW_DIR");
    if (!env.isEmpty()) return QFileInfo::exists(env + "/manifest.json") ? env : QString();
    const QString dir = baseDir() + "/" + kVersion;
    return matchesManifest(dir, false) ? dir : QString();
}

bool available() { return !QLatin1String(kSha256).isEmpty(); }

InstallResult install(const std::function<void(int)>& progress) {
    InstallResult r;
    if (QLatin1String(kSha256).isEmpty()) { r.message = "The GeForce NOW add-on is not published yet"; return r; }
    QTemporaryDir tmp;
    if (!tmp.isValid()) { r.message = "Cannot create a temporary folder"; return r; }
    const QString archive = tmp.filePath("veyamux-opennow.tar.gz");
    QString error;
    if (!veyamux::httpsDownload(QString::fromLatin1(kUrl), archive, kMaxBytes, progress, error)) {
        r.message = "Download failed (" + QString(kUrl) + "): " + error;
        return r;
    }
    if (veyamux::fileSha256(archive) != QLatin1String(kSha256)) {
        r.message = "The downloaded file does not match the expected checksum, so it was not installed";
        return r;
    }
    // only plain files under opennow/
    QProcess list;
    list.start("tar", {"-tzf", archive});
    if (!list.waitForFinished(60000) || list.exitCode() != 0) { r.message = "tar could not read the archive"; return r; }
    for (QString e : QString::fromUtf8(list.readAllStandardOutput()).split('\n', Qt::SkipEmptyParts)) {
        while (e.startsWith("./")) e = e.mid(2);
        const QStringList parts = e.split('/', Qt::SkipEmptyParts);
        if (e.startsWith('/') || parts.contains("..") || parts.isEmpty() || parts.first() != "opennow" || parts.size() > 2) {
            r.message = "unexpected file in the archive: " + e;
            return r;
        }
    }
    const QString unpack = tmp.filePath("x");
    QDir().mkpath(unpack);
    QProcess tar;
    tar.start("tar", {"-xzf", archive, "-C", unpack, "--no-same-owner"});
    if (!tar.waitForFinished(120000) || tar.exitCode() != 0) { r.message = "Unpacking failed: " + QString::fromUtf8(tar.readAllStandardError()); return r; }
    if (!matchesManifest(unpack + "/opennow", true, &error)) { r.message = "The add-on is not complete: " + error; return r; }
    const QString target = baseDir() + "/" + kVersion;
    QDir(target).removeRecursively();
    QDir().mkpath(baseDir());
    if (!QDir().rename(unpack + "/opennow", target)) {
        // across file systems: copy
        QDir().mkpath(target);
        for (const QString& f : QDir(unpack + "/opennow").entryList(QDir::Files))
            if (!QFile::copy(unpack + "/opennow/" + f, target + "/" + f)) { r.message = "Cannot write " + target; return r; }
    }
    // (QFile::copy keeps no execute bit: the core is a program)
    QFile::setPermissions(target + "/opennow-core", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::ExeGroup);
    r.ok = true;
    r.message = "GeForce NOW was installed into " + target;
    return r;
}

} // namespace gfnaddon
