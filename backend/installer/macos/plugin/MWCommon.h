/*
 * MoonlightWeb — macOS Installer.app plugin, shared helpers.
 *
 * The single "Internet" InstallerPane asks the one question the Windows Inno
 * installer asks, then hands the answer to the .pkg postinstall (which runs as
 * root) through a plist in /tmp: the internet flag and the exact wording it was
 * given for.
 *
 * It used to carry a Sunshine username and password through that same file, in
 * plaintext, plus the path of a DMG the pane had downloaded. None of it exists
 * any more: the app captures and encodes this Mac itself (design §20).
 */
#import <Cocoa/Cocoa.h>

// Hand-off plist read by scripts/postinstall via `defaults read`. The extension
// is added by NSDictionary/`defaults`; keep the base path in sync with the
// script's HANDOFF variable.
static NSString *const kMWHandoffPath = @"/tmp/moonlightweb-provisioning.plist";

// The Internet opt-in agreement, in the two blocks it is TYPESET as — the
// checkbox's own line, then the explanation under it — and, joined by a single
// space, the one string handed to the server as the consent text of its
// versioned consent record.
//
// Split for legibility, not for meaning: a checkbox whose title ran to six
// wrapped lines was the shape that shipped first, and it read badly. The web
// wizard already lays the same agreement out this way (body, then the line the
// user ticks). What is recorded stays byte for byte what is displayed, which is
// the whole point of having one source of truth here.
//
// It must name every party that learns something — the router, the peer, the
// introduction server, the STUN server — because what is recorded has to be
// what was read.
static inline NSString *MWInternetConsentLead(void)
{
    return @"Allow the Internet link (recommended).";
}

static inline NSString *MWInternetConsentBody(void)
{
    return @"The router is asked (UPnP) to open the streaming ports: one or two that "
           @"every stream shares, and TCP 443 only while a browser on a network that lets "
           @"nothing else out needs it. They carry nothing but the encrypted stream, and "
           @"every connection on them authenticates first. A rendezvous server introduces "
           @"the two sides, so this Mac's public IP is seen only by that server and by "
           @"whoever holds the link; a MoonlightWeb STUN server, or a public one "
           @"(Google, Cloudflare) as a fallback, is asked what that address is. No DNS "
           @"record, no certificate, port 80 stays closed.";
}

static inline NSString *MWInternetConsentText(void)
{
    return [NSString stringWithFormat:@"%@ %@", MWInternetConsentLead(), MWInternetConsentBody()];
}

// The server's settings file in Qt's QStandardPaths::AppDataLocation →
// ~/Library/Application Support/<org>/<app>, both "MoonlightWeb": server.json,
// or settings.json, its name until 0.5.0, when the server has not run since
// (an update from 0.5.0 finds only that one: the server copies it to
// server.json at its first start). nil when neither is there.
static inline NSString *MWSettingsFilePath(void)
{
    NSArray<NSString *> *base =
        NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
    if (base.count == 0)
        return nil;
    NSString *dir = [base.firstObject stringByAppendingPathComponent:@"MoonlightWeb/MoonlightWeb"];
    for (NSString *name in @[ @"server.json", @"settings.json" ]) {
        NSString *path = [dir stringByAppendingPathComponent:name];
        if ([[NSFileManager defaultManager] fileExistsAtPath:path])
            return path;
    }
    return nil;
}

// True when a prior install already authorized the public Internet link: the
// server persists internet_access_enabled in its settings file, so a re-install
// pre-ticks the opt-in instead of silently forgetting it. Absent file / key →
// NO (first install stays unchecked).
static inline BOOL MWInternetAlreadyAuthorized(void)
{
    NSString *path = MWSettingsFilePath();
    if (!path)
        return NO;
    NSData *data = [NSData dataWithContentsOfFile:path];
    if (!data)
        return NO;
    id json = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    if (![json isKindOfClass:[NSDictionary class]])
        return NO;
    return [[(NSDictionary *)json objectForKey:@"internet_access_enabled"] boolValue];
}

// The per-user LaunchAgent this pkg writes for start-at-login (postinstall) and
// the app's own switch drives afterwards (Autostart.cpp, tray menu, admin page).
// Same label as build-pkg.sh substitutes into postinstall for the production
// edition; the DEV edition's pane reads the production one, like the settings
// path above — a known approximation, not worth a second template.
static inline NSString *MWLoginItemPath(void)
{
    return [NSHomeDirectory()
        stringByAppendingPathComponent:@"Library/LaunchAgents/com.moonlightweb.agent.plist"];
}

// True when MoonlightWeb was installed here before: the app's settings file
// (either name) is the only durable trace an install leaves that survives a
// bundle replacement.
static inline BOOL MWPreviousInstallExists(void)
{
    return MWSettingsFilePath() != nil;
}

// What the start-at-login box should show: on for a first install; on an
// update, whatever the machine does today — the user may have switched it off
// from the tray since, and an installer that re-ticked it would undo that.
static inline BOOL MWAutostartDefault(void)
{
    if (!MWPreviousInstallExists())
        return YES;
    return [[NSFileManager defaultManager] fileExistsAtPath:MWLoginItemPath()];
}

// Merge key/values into the hand-off plist (created if absent), preserving keys
// written earlier. 0600 out of habit rather than need now that no credential
// travels through it: the postinstall (root) reads and deletes it.
static inline void MWHandoffMerge(NSDictionary *values)
{
    NSMutableDictionary *d =
        [NSMutableDictionary dictionaryWithContentsOfFile:kMWHandoffPath] ?: [NSMutableDictionary dictionary];
    [d addEntriesFromDictionary:values];
    [d writeToFile:kMWHandoffPath atomically:YES];
    [[NSFileManager defaultManager] setAttributes:@{NSFilePosixPermissions : @0600}
                                     ofItemAtPath:kMWHandoffPath
                                            error:nil];
}
