/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include "HostTranslator.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

const QList<HostTranslator::Text>& HostTranslator::texts()
{
    // Each English text exactly as its tr() writes it; en.json holds the same
    // (tests/test_host_translator.cpp holds both to it).
    static const QList<Text> kTexts = {
        // The tray's menu (TrayManager.cpp).
        {"Server runs as a system service", "tray.serviceHeader"},
        {"Streaming", "tray.streaming"},
        {"Streaming (%1)", "tray.streamingCount"},
        {"&Open", "tray.open"},
        {"&Server Settings", "tray.serverSettings"},
        {"Start at &login", "tray.startAtLogin"},
        {"&Restart", "tray.restart"},
        {"&Restart Server", "tray.restartServer"},
        {"&Quit", "tray.quit"},
        {"&Quit Server", "tray.quitServer"},
        {"Could not enable start at login", "tray.autostartOnFailed"},
        {"Could not disable start at login", "tray.autostartOffFailed"},
        {"Start at login was set up by the installer, with administrator rights. Run the "
         "installer again to change it.",
         "tray.autostartDenied"},
        {"Restarting the server…", "tray.restarting"},
        {"a paired device", "tray.pairedDevice"},
        {"Browser at %1 let in by %2 until %3, over unencrypted HTTP. You can revoke it in "
         "Active sessions.",
         "tray.letIn"},
        // Who watches this screen: notices, tooltip, menu (ViewerNotices.cpp).
        {"This computer", "notice.thisComputer"},
        {"Someone", "notice.someone"},
        {"%1 stopped streaming this screen", "notice.stopped"},
        {"%1 streamed this screen from %2 to %3", "notice.streamed"},
        {"Security notice: %1 has been streaming this screen over plain HTTP since %2",
         "notice.httpSince"},
        {"Security notice: %1 started streaming this screen over plain HTTP", "notice.httpStarted"},
        {"%1 has been streaming this screen since %2", "notice.since"},
        {"%1 started streaming this screen", "notice.started"},
        {"Disconnect %1", "notice.disconnect"},
        {"Disconnect %1 (%2, plain HTTP)", "notice.disconnectHttpAddress"},
        {"Disconnect %1 (plain HTTP)", "notice.disconnectHttp"},
        {"Security notice: %1 is streaming over plain HTTP", "notice.httpOne"},
        {"Security notice: %1 are streaming over plain HTTP", "notice.httpMany"},
        {"Security notice: devices streaming over plain HTTP: %1", "notice.httpCount"},
        {"%1, %2 to %3", "notice.viewerSpan"},
        {"%1, since %2", "notice.viewerSince"},
        // A launch that starts nothing (server/LocalChannel.cpp).
        {"MoonlightWeb did not start: another program holds its local channel. Restart this "
         "PC; if it happens again, tell its administrator.",
         "launch.refused"},
        {"MoonlightWeb runs as a service on this PC; ask its administrator.", "launch.gate"},
    };
    return kTexts;
}

QStringList HostTranslator::catalogRoots(bool devFlag)
{
    return catalogRoots(devFlag, QCoreApplication::applicationDirPath());
}

QStringList HostTranslator::catalogRoots(bool devFlag, const QString& exe)
{
    QStringList roots;
    // Never a root without it: "/frontend/" alone would be the drive's.
    if (!exe.isEmpty()) {
        roots.append(exe + QStringLiteral("/frontend/"));
#ifdef Q_OS_MACOS
        roots.append(exe + QStringLiteral("/../Resources/frontend/"));
#endif
    }
#ifdef FRONTEND_DIR
    // The source tree: what a --dev instance run from its build folder serves.
    // FRONTEND_DIR is a string set by CMake; cppcheck, checking this #ifdef
    // branch, gives the macro the value 1 and reads QStringLiteral's sizeof.
    // cppcheck-suppress sizeofwithnumericparameter
    if (devFlag) roots.append(QStringLiteral(FRONTEND_DIR));
#else
    Q_UNUSED(devFlag);
#endif
    return roots;
}

QString HostTranslator::pickLanguage(const QStringList& uiLanguages, const QStringList& available)
{
    const auto base = [](const QString& tag) { return tag.left(2).toLower(); };
    for (QString tag : uiLanguages) {
        tag.replace(QLatin1Char('_'), QLatin1Char('-'));
        if (base(tag) == QLatin1String("en")) return QString();
        for (const QString& file : available)
            if (file.compare(tag, Qt::CaseInsensitive) == 0) return file;
        for (const QString& file : available)
            if (file.compare(base(tag), Qt::CaseInsensitive) == 0) return file;
        for (const QString& file : available)
            if (base(file) == base(tag)) return file;
    }
    return QString();
}

namespace {

QSet<int> placeholders(const QString& text)
{
    static const QRegularExpression re(QStringLiteral("%(\\d+)"));
    QSet<int> out;
    for (auto it = re.globalMatch(text); it.hasNext();)
        out.insert(it.next().captured(1).toInt());
    return out;
}

/// Control characters, and the ones that turn text around or hide in it.
bool unusual(QChar c)
{
    const char16_t u = c.unicode();
    return c.category() == QChar::Other_Control || u == 0x061C || (u >= 0x200B && u <= 0x200F) ||
           u == 0x2028 || u == 0x2029 || (u >= 0x202A && u <= 0x202E) ||
           (u >= 0x2066 && u <= 0x2069) || u == 0xFEFF;
}

/// The & that marks a menu's letter: each one not doubled.
int mnemonics(const QString& text, bool* wellFormed)
{
    int count = 0;
    bool ok = true;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) != QLatin1Char('&')) continue;
        if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('&')) {
            ++i;
            continue;
        }
        ++count;
        if (i + 1 >= text.size() || text.at(i + 1).isSpace()) ok = false;
    }
    if (wellFormed) *wellFormed = ok;
    return count;
}

} // namespace

bool HostTranslator::acceptable(const QString& source, const QString& translation)
{
    if (translation.trimmed().isEmpty()) return false;
    if (translation.size() > std::min<qsizetype>(512, 4 * source.size())) return false;
    if (placeholders(translation) != placeholders(source)) return false;
    for (QChar c : translation)
        if (unusual(c) && !source.contains(c)) return false;
    bool wellFormed = false;
    const int wanted = mnemonics(source, nullptr);
    const int found = mnemonics(translation, &wellFormed);
    if (translation.count(QLatin1String("&&")) != source.count(QLatin1String("&&"))) return false;
    return wanted == 0 ? found == 0 : (found == 1 && wellFormed);
}

bool HostTranslator::loadCatalog(const QByteArray& json)
{
    m_Text.clear();
    m_Refused = 0;
    if (json.size() > kMaxCatalogBytes) return false;
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return false;
    const QJsonObject host = doc.object().value(QLatin1String("host")).toObject();
    for (const Text& t : texts()) {
        const QString key = QString::fromLatin1(t.key);
        const int dot = int(key.indexOf(QLatin1Char('.')));
        const QJsonValue value = host.value(key.left(dot)).toObject().value(key.mid(dot + 1));
        if (!value.isString()) continue;
        const QString source = QString::fromUtf8(t.source);
        if (acceptable(source, value.toString()))
            m_Text.insert(source, value.toString());
        else
            ++m_Refused;
    }
    return true;
}

QString HostTranslator::translate(const char* context, const char* sourceText,
                                  const char* disambiguation, int n) const
{
    Q_UNUSED(context);
    Q_UNUSED(disambiguation);
    Q_UNUSED(n);
    if (!sourceText) return QString();
    // A null QString is "no translation": Qt then shows the English.
    return m_Text.value(QString::fromUtf8(sourceText));
}

QString HostTranslator::install(bool devFlag)
{
    static const QRegularExpression fileName(QStringLiteral("^([a-z]{2}(-[A-Z]{2})?)\\.json$"));
    for (const QString& root : catalogRoots(devFlag)) {
        const QDir dir(root + QStringLiteral("locales"));
        if (!dir.exists()) continue;
        QStringList available;
        for (const QString& f : dir.entryList({QStringLiteral("*.json")}, QDir::Files)) {
            const QRegularExpressionMatch m = fileName.match(f);
            if (m.hasMatch() && m.captured(1) != QLatin1String("en"))
                available.append(m.captured(1));
        }
        const QString lang = pickLanguage(QLocale::system().uiLanguages(), available);
        if (lang.isEmpty()) return QStringLiteral("[HostTranslator] English");
        QFile file(dir.filePath(lang + QStringLiteral(".json")));
        if (!file.open(QIODevice::ReadOnly))
            return QStringLiteral("[HostTranslator] %1: catalog unreadable, English").arg(lang);
        // Read one byte past the cap, so a larger file is seen as such.
        const QByteArray bytes = file.read(kMaxCatalogBytes + 1);
        // Owned by the application from here: installed once, for its lifetime.
        auto* translator = new HostTranslator;
        if (!translator->loadCatalog(bytes)) {
            delete translator;
            return QStringLiteral("[HostTranslator] %1: catalog not loaded, English").arg(lang);
        }
        QCoreApplication::installTranslator(translator);
        translator->setParent(QCoreApplication::instance());
        return QStringLiteral("[HostTranslator] %1: %2 of %3 texts, %4 left out")
            .arg(lang)
            .arg(translator->kept())
            .arg(texts().size())
            .arg(translator->refused());
    }
    return QStringLiteral("[HostTranslator] no catalog, English");
}
