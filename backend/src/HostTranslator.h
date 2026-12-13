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

#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QTranslator>

/**
 * The words this machine shows its own user — the tray menu, its tooltip and
 * notices, the note of a launch that starts nothing — in the language of the
 * desktop they appear on.
 *
 * They are written in English with tr() where they are shown. Their
 * translations live in the frontend's catalogs (frontend/locales/<lang>.json,
 * section "host"), so one set of files holds every language and one check
 * (frontend/scripts/check-i18n.cjs) keeps them complete. kTexts below says
 * which key stands for which English text.
 *
 * The catalog is read once, at startup, from the installation's own frontend
 * folder: never the working directory, an environment variable or a per-user
 * folder (catalogRoots). A translation stands for its English text only if it
 * passes acceptable(); any other is left out and the English shows.
 */
class HostTranslator : public QTranslator
{
public:
    struct Text
    {
        const char* source; ///< as written in tr()
        const char* key;    ///< under "host" in the catalogs
    };
    /// Every text this machine translates, and its key.
    static const QList<Text>& texts();

    /// Where the catalogs are looked for, in order: the installation's frontend
    /// folder (next to the executable, and in the bundle's Resources on macOS),
    /// and the source tree's for a --dev instance (@p devFlag) only. None of the
    /// installation's when the executable's folder is not known.
    static QStringList catalogRoots(bool devFlag);
    /// The same, for an executable in @p exeDir (applicationDirPath()).
    static QStringList catalogRoots(bool devFlag, const QString& exeDir);

    /// The catalog for a desktop whose languages are @p uiLanguages, most
    /// wanted first (QLocale::uiLanguages()), among the files @p available
    /// ("fr", "pt-BR"...): the language as written, else its first two
    /// letters, else another country's form of it. Empty for English, and when
    /// none is there.
    static QString pickLanguage(const QStringList& uiLanguages, const QStringList& available);

    /// Whether @p translation may stand for @p source: the same %1..%N, at
    /// most 4 times as long and never over 512 characters, no control, line
    /// separator or direction character the source has not, and a menu's & letter kept
    /// once, anywhere (or none, when the source has none).
    static bool acceptable(const QString& source, const QString& translation);

    /// Keeps the acceptable translations of a catalog's bytes. False when they
    /// are not a catalog (too large, or not JSON); nothing is kept then.
    bool loadCatalog(const QByteArray& json);
    /// Texts kept, and left out by acceptable(), from the last loadCatalog().
    int kept() const { return int(m_Text.size()); }
    int refused() const { return m_Refused; }

    /// Reads the catalog of this desktop's language and installs it in the
    /// application. One line for the log: which language, how many texts.
    static QString install(bool devFlag);

    bool isEmpty() const override { return m_Text.isEmpty(); }
    QString translate(const char* context, const char* sourceText,
                      const char* disambiguation = nullptr, int n = -1) const override;

    /// Larger than any catalog is meant to be (about 120 kB in 2026).
    static constexpr qint64 kMaxCatalogBytes = 2 * 1024 * 1024;

private:
    QHash<QString, QString> m_Text; ///< English text → its translation
    int m_Refused = 0;
};
