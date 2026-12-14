/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The server never reads an OpenSSL configuration file (OpensslNoConfig.h).
 * Checked in a process of its own (ossl_noconfig_probe.cpp), since OpenSSL
 * starts only once per process: the probe gets a configuration file in its
 * environment that would make its SHA-256 request fail if it were read, and
 * must still find SHA-256. On Windows the probe must also have loaded the
 * libcrypto that sits next to it, the one the server ships with.
 */
#include "test_framework.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>

void run_openssl_noconfig_tests()
{
    SECTION("OpenSSL: the configuration file is never read");

    QString probe =
        QCoreApplication::applicationDirPath() + QStringLiteral("/mw-ossl-noconfig-probe");
#ifdef Q_OS_WIN
    probe += QStringLiteral(".exe");
#endif
    CHECK(QFileInfo::exists(probe));

    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const QString cnf = tmp.filePath(QStringLiteral("openssl.cnf"));
    {
        QFile f(cnf);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        // Read, this would leave no SHA-256: only a FIPS provider has one
        // under this property, and none is loaded.
        f.write("openssl_conf = openssl_init\n"
                "[openssl_init]\n"
                "alg_section = evp_properties\n"
                "[evp_properties]\n"
                "default_properties = fips=yes\n");
    }

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("OPENSSL_CONF"), QDir::toNativeSeparators(cnf));
    QProcess p;
    p.setProcessEnvironment(env);
    p.start(probe, {});
    CHECK(p.waitForFinished(30000));
    CHECK(p.exitStatus() == QProcess::NormalExit);
    CHECK_EQ(p.exitCode(), 0);

#ifdef Q_OS_WIN
    const QString loaded = QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
    CHECK(!loaded.isEmpty());
    CHECK(QFileInfo(loaded).absolutePath().compare(QCoreApplication::applicationDirPath(),
                                                   Qt::CaseInsensitive) == 0);
#endif

    CHECK(tmp.remove());
}
