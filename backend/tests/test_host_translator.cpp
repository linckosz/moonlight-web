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

// HostTranslator: the tray's words in the desktop's language — every English
// text has its key in en.json, the catalogs shipped pass the checks, where a
// catalog may be read from, which language a desktop gets, and what a
// translation may not do.

#include "test_framework.h"

#include "HostTranslator.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>

namespace {

QJsonObject hostSection(const QString& lang)
{
    QFile f(QStringLiteral(FRONTEND_DIR) + QStringLiteral("locales/") + lang +
            QStringLiteral(".json"));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object().value(QLatin1String("host")).toObject();
}

QString valueAt(const QJsonObject& host, const QString& key)
{
    const int dot = int(key.indexOf(QLatin1Char('.')));
    return host.value(key.left(dot)).toObject().value(key.mid(dot + 1)).toString();
}

QByteArray catalog(const QJsonObject& host)
{
    return QJsonDocument(QJsonObject{{QStringLiteral("host"), host}}).toJson();
}

} // namespace

void run_host_translator_tests()
{
    using HT = HostTranslator;

    SECTION("HostTranslator: every English text has its key in en.json, and only those");
    {
        const QJsonObject en = hostSection(QStringLiteral("en"));
        CHECK(!en.isEmpty());
        QSet<QString> keys, sources;
        for (const HT::Text& t : HT::texts()) {
            const QString key = QString::fromLatin1(t.key);
            CHECK(!keys.contains(key));
            CHECK(!sources.contains(QString::fromUtf8(t.source)));
            keys.insert(key);
            sources.insert(QString::fromUtf8(t.source));
            if (valueAt(en, key) != QString::fromUtf8(t.source))
                std::fprintf(stderr, "  en.json host.%s differs from its tr()\n", t.key);
            CHECK_EQ(valueAt(en, key), QString::fromUtf8(t.source));
        }
        int inCatalog = 0;
        for (auto group = en.begin(); group != en.end(); ++group) {
            const QJsonObject texts = group->toObject();
            for (auto it = texts.begin(); it != texts.end(); ++it) {
                ++inCatalog;
                CHECK(keys.contains(group.key() + QLatin1Char('.') + it.key()));
            }
        }
        CHECK_EQ(inCatalog, int(HT::texts().size()));
    }

    SECTION("HostTranslator: every catalog shipped is taken whole");
    {
        const QDir dir(QStringLiteral(FRONTEND_DIR) + QStringLiteral("locales"));
        const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files);
        CHECK(files.size() > 1);
        for (const QString& file : files) {
            QFile f(dir.filePath(file));
            CHECK(f.open(QIODevice::ReadOnly));
            HT t;
            CHECK(t.loadCatalog(f.readAll()));
            if (t.kept() != int(HT::texts().size()))
                std::fprintf(stderr, "  %s: %d kept, %d left out\n", qPrintable(file), t.kept(),
                             t.refused());
            CHECK_EQ(t.kept(), int(HT::texts().size()));
            CHECK_EQ(t.refused(), 0);
        }
    }

    SECTION("HostTranslator: a catalog is read from the installation, the source tree under --dev");
    {
        const QString exe = QCoreApplication::applicationDirPath();
        CHECK(!exe.isEmpty());
        const QStringList installed = HT::catalogRoots(false);
        CHECK_EQ(installed, HT::catalogRoots(false, exe));
#ifdef Q_OS_MACOS
        // The bundle's Resources, on macOS only.
        CHECK_EQ(installed, QStringList({exe + QStringLiteral("/frontend/"),
                                         exe + QStringLiteral("/../Resources/frontend/")}));
#else
        CHECK_EQ(installed, QStringList({exe + QStringLiteral("/frontend/")}));
#endif
        CHECK(!installed.contains(QStringLiteral(FRONTEND_DIR)));
        const QStringList dev = HT::catalogRoots(true);
        CHECK_EQ(dev.size(), installed.size() + 1);
        CHECK_EQ(dev.mid(0, installed.size()), installed);
        CHECK_EQ(dev.last(), QStringLiteral(FRONTEND_DIR));
        // No executable's folder, no installation's root: never the drive's.
        CHECK(HT::catalogRoots(false, QString()).isEmpty());
        CHECK_EQ(HT::catalogRoots(true, QString()), QStringList({QStringLiteral(FRONTEND_DIR)}));
    }

    SECTION("HostTranslator: the desktop's language, as the frontend picks it");
    {
        const QStringList shipped = {QStringLiteral("fr"), QStringLiteral("pt-BR"),
                                     QStringLiteral("tr"), QStringLiteral("zh")};
        const auto pick = [&](const QStringList& ui) { return HT::pickLanguage(ui, shipped); };
        CHECK_EQ(pick({QStringLiteral("fr-FR")}), QStringLiteral("fr"));
        CHECK_EQ(pick({QStringLiteral("fr_CA")}), QStringLiteral("fr"));
        CHECK_EQ(pick({QStringLiteral("pt-BR")}), QStringLiteral("pt-BR"));
        // Another country's Portuguese still reads the one there is.
        CHECK_EQ(pick({QStringLiteral("pt-PT")}), QStringLiteral("pt-BR"));
        CHECK_EQ(pick({QStringLiteral("zh-Hans-CN")}), QStringLiteral("zh"));
        // The first wanted that is there; English wanted first is English.
        CHECK_EQ(pick({QStringLiteral("ja-JP"), QStringLiteral("tr-TR")}), QStringLiteral("tr"));
        CHECK(pick({QStringLiteral("en-US"), QStringLiteral("fr-FR")}).isEmpty());
        CHECK(pick({QStringLiteral("ja-JP")}).isEmpty());
        CHECK(pick({}).isEmpty());
    }

    SECTION("HostTranslator: what a translation may not do");
    {
        const QString letIn = QStringLiteral("Browser at %1 let in by %2 until %3");
        CHECK(HT::acceptable(letIn, QStringLiteral("Navigateur %1, admis par %2 jusqu'à %3")));
        // The same %N, no more and no fewer: .arg() would shift.
        CHECK(!HT::acceptable(letIn, QStringLiteral("Navigateur %1 admis par %2")));
        CHECK(!HT::acceptable(letIn, QStringLiteral("Navigateur %1 admis par %2 à %3 (%4)")));
        CHECK(HT::acceptable(letIn, QStringLiteral("%3 : %2 a admis %1")));
        // Length: 4 times the English, and never over 512.
        const QString someone = QStringLiteral("Someone");
        CHECK(HT::acceptable(someone, QString(28, QLatin1Char('x'))));
        CHECK(!HT::acceptable(someone, QString(29, QLatin1Char('x'))));
        const QString longSource(200, QLatin1Char('y'));
        CHECK(HT::acceptable(longSource, QString(512, QLatin1Char('x'))));
        CHECK(!HT::acceptable(longSource, QString(513, QLatin1Char('x'))));
        CHECK(!HT::acceptable(someone, QString()));
        CHECK(!HT::acceptable(someone, QStringLiteral("   ")));
        // No line break, control or direction character the English has not.
        CHECK(!HT::acceptable(someone, QStringLiteral("Quel\nqu'un")));
        CHECK(!HT::acceptable(someone, QStringLiteral("Quel\tqu'un")));
        CHECK(!HT::acceptable(someone,
                              QStringLiteral("Quel") + QChar(0x202E) + QStringLiteral("qu'un")));
        CHECK(!HT::acceptable(someone,
                              QStringLiteral("Quel") + QChar(0x200B) + QStringLiteral("qu'un")));
        for (const char16_t c : {0x2028, 0x2029, 0x061C, 0xFEFF, 0x2066})
            CHECK(!HT::acceptable(someone,
                                  QStringLiteral("Quel") + QChar(c) + QStringLiteral("qu'un")));
        CHECK(HT::acceptable(QStringLiteral("a\nb"), QStringLiteral("c\nd")));
        // A menu's & letter: once, anywhere, on any letter.
        const QString open = QStringLiteral("&Open");
        CHECK(HT::acceptable(open, QStringLiteral("&Ouvrir")));
        CHECK(HT::acceptable(open, QStringLiteral("打开(&O)")));
        CHECK(HT::acceptable(open, QStringLiteral("&Открыть")));
        CHECK(!HT::acceptable(open, QStringLiteral("Ouvrir")));
        CHECK(!HT::acceptable(open, QStringLiteral("&Ou&vrir")));
        CHECK(!HT::acceptable(open, QStringLiteral("& Ouvrir")));
        CHECK(!HT::acceptable(open, QStringLiteral("Ouvrir&")));
        CHECK(!HT::acceptable(open, QStringLiteral("&&Ouvrir")));
        // None where the English has none: a name would lose a letter to it.
        CHECK(!HT::acceptable(QStringLiteral("Disconnect %1"), QStringLiteral("&Déconnecter %1")));
        CHECK(HT::acceptable(QStringLiteral("Disconnect %1"), QStringLiteral("Déconnecter %1")));
    }

    SECTION("HostTranslator: the checks and catalogs hide no invisible character");
    {
        // What a reviewer cannot see in a diff: written as \u escapes instead.
        const auto invisible = [](char16_t u) {
            return u == 0x061C || (u >= 0x200B && u <= 0x200F) || u == 0x2028 || u == 0x2029 ||
                   (u >= 0x202A && u <= 0x202E) || (u >= 0x2066 && u <= 0x2069) || u == 0xFEFF;
        };
        QStringList files = {
            QStringLiteral(FRONTEND_DIR) + QStringLiteral("scripts/check-i18n.cjs"),
            QStringLiteral(FRONTEND_DIR) + QStringLiteral("../backend/src/HostTranslator.cpp"),
        };
        const QDir locales(QStringLiteral(FRONTEND_DIR) + QStringLiteral("locales"));
        for (const QString& f : locales.entryList({QStringLiteral("*.json")}, QDir::Files))
            files.append(locales.filePath(f));
        for (const QString& path : files) {
            QFile f(path);
            CHECK(f.open(QIODevice::ReadOnly));
            const QString text = QString::fromUtf8(f.readAll());
            const bool clean = std::none_of(text.cbegin(), text.cend(),
                                            [&](QChar c) { return invisible(c.unicode()); });
            if (!clean)
                std::fprintf(stderr, "  %s holds an invisible character\n", qPrintable(path));
            CHECK(clean);
        }
    }

    SECTION("HostTranslator: a catalog keeps what passes, English for the rest");
    {
        HT t;
        CHECK(!t.loadCatalog(QByteArrayLiteral("{ not json")));
        CHECK(!t.loadCatalog(QByteArrayLiteral("[]")));
        CHECK(!t.loadCatalog(QByteArray(HT::kMaxCatalogBytes + 1, ' ')));
        CHECK(t.isEmpty());

        const QJsonObject host{
            {QStringLiteral("tray"),
             QJsonObject{{QStringLiteral("open"), QStringLiteral("&Ouvrir")},
                         {QStringLiteral("quit"), QStringLiteral("Quitter")},
                         {QStringLiteral("streamingCount"), QStringLiteral("En cours : %2")}}},
            {QStringLiteral("notice"),
             QJsonObject{{QStringLiteral("someone"), QStringLiteral("Quelqu'un")}}},
        };
        CHECK(t.loadCatalog(catalog(host)));
        CHECK_EQ(t.kept(), 2);
        CHECK_EQ(t.refused(), 2);
        CHECK_EQ(t.translate("TrayManager", "&Open"), QStringLiteral("&Ouvrir"));
        CHECK_EQ(t.translate("TrayManager", "Someone"), QStringLiteral("Quelqu'un"));
        CHECK(t.translate("TrayManager", "&Quit").isNull());
        CHECK(t.translate("TrayManager", "Streaming (%1)").isNull());
        CHECK(t.translate("TrayManager", "Not a host text").isNull());

        // Installed, it is what tr() answers; the rest stays English.
        QCoreApplication::installTranslator(&t);
        CHECK_EQ(QCoreApplication::translate("TrayManager", "&Open"), QStringLiteral("&Ouvrir"));
        CHECK_EQ(QCoreApplication::translate("TrayManager", "&Quit"), QStringLiteral("&Quit"));
        QCoreApplication::removeTranslator(&t);
        CHECK_EQ(QCoreApplication::translate("TrayManager", "&Open"), QStringLiteral("&Open"));
    }
}
