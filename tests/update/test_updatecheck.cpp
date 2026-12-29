/*
 * Software Update's checks: a GitHub "releases/latest" reply (which .deb
 * it picks, which tags it refuses), apt's upgrade simulation, and Debian
 * version order through dpkg itself. No network; nothing is installed.
 */
#include <QCoreApplication>
#include <QTextStream>

#include "updatecheck.h"

static int fails;

static void check(bool ok, const QString &what) {
	QTextStream(stdout) << (ok ? "ok    " : "FAIL  ") << what << "\n";
	fails += !ok;
}

static const char RELEASE[] = R"({
  "tag_name": "v0.2.0",
  "name": "ZacOS 9 0.2.0",
  "body": "Global menus.",
  "assets": [
    { "name": "zacos9-dbgsym_0.2.0_amd64.deb",
      "browser_download_url": "https://github.com/o/r/releases/download/v0.2.0/zacos9-dbgsym_0.2.0_amd64.deb" },
    { "name": "zacos9_0.2.0_arm64.deb",
      "browser_download_url": "https://github.com/o/r/releases/download/v0.2.0/zacos9_0.2.0_arm64.deb" },
    { "name": "zacos9_0.2.0_amd64.deb",
      "digest": "sha256:ABCDEF0123",
      "browser_download_url": "https://github.com/o/r/releases/download/v0.2.0/zacos9_0.2.0_amd64.deb" },
    { "name": "zacos9-session_0.2.0_amd64.deb",
      "digest": "sha256:1111",
      "browser_download_url": "https://github.com/o/r/releases/download/v0.2.0/zacos9-session_0.2.0_amd64.deb" },
    { "name": "zacos9-greeter_0.2.0_amd64.deb",
      "digest": "sha256:2222",
      "browser_download_url": "https://github.com/o/r/releases/download/v0.2.0/zacos9-greeter_0.2.0_amd64.deb" },
    { "name": "zacos9-executor_0.2.0_amd64.deb",
      "digest": "sha256:4444",
      "browser_download_url": "https://github.com/o/r/releases/download/v0.2.0/zacos9-executor_0.2.0_amd64.deb" },
    { "name": "zacos9-claris-emailer_amd64.deb",
      "browser_download_url": "https://github.com/o/r/releases/download/v0.2.0/zacos9-claris-emailer_amd64.deb" },
    { "name": "zacos9-claris-emailer_0.1.0_amd64.deb",
      "digest": "sha256:3333",
      "browser_download_url": "https://github.com/o/r/releases/download/v0.2.0/zacos9-claris-emailer_0.1.0_amd64.deb" }
  ]
})";

int main(int argc, char *argv[]) {
	QCoreApplication app(argc, argv);

	/* ---- releases ---- */
	Release r = parseRelease(RELEASE, "amd64");
	check(r.valid, "a release with an amd64 package is valid");
	check(r.version == "0.2.0", "the version is the tag without its v");
	check(r.tag == "v0.2.0", "the tag itself is kept for the release page's URLs");
	check(r.packages.size() == 5,
		"the release keeps zacos9, session, greeter, Executor 2000 and the Claris Emailer package for amd64");
	check(r.packages.size() == 5 &&
		r.packages[0].name == "zacos9_0.2.0_amd64.deb" &&
		r.packages[1].name == "zacos9-session_0.2.0_amd64.deb" &&
		r.packages[2].name == "zacos9-greeter_0.2.0_amd64.deb" &&
		r.packages[3].name == "zacos9-executor_0.2.0_amd64.deb" &&
		r.packages[4].name == "zacos9-claris-emailer_0.1.0_amd64.deb",
		"the metapackage comes first, then the packages it needs, Executor 2000, then Claris Emailer");
	check(r.packages.size() == 5 && r.packages[0].sha256 == "abcdef0123" &&
		r.packages[1].sha256 == "1111" && r.packages[2].sha256 == "2222" &&
		r.packages[3].sha256 == "4444" && r.packages[4].sha256 == "3333",
		"each digest is kept, lower case, without sha256:, and the stable alias is skipped");
	check(r.packages.size() == 5 && r.packages[0].package == "zacos9" &&
		r.packages[1].package == "zacos9-session" &&
		r.packages[2].package == "zacos9-greeter" &&
		r.packages[3].package == "zacos9-executor" &&
		r.packages[4].package == "zacos9-claris-emailer",
		"each asset keeps its Debian package name");
	check(findReleasePackage(r, "zacos9-executor") != nullptr &&
		findReleasePackage(r, "zacos9-executor")->name == "zacos9-executor_0.2.0_amd64.deb",
		"the Executor 2000 package can be found in a release by package name");
	check(findReleasePackage(r, "zacos9-emulators") == nullptr,
		"an absent package is not found");
	const auto missing = missingReleasePackages(r, "0.2.0", "");
	check(missing.size() == 1 && missing[0].package == "zacos9-executor" &&
		missing[0].name == "zacos9-executor_0.2.0_amd64.deb",
		"the installed release offers its missing Executor 2000 package");
	check(missingReleasePackages(r, "0.2.0", "0~git20261219.ae3433c").empty(),
		"an installed Executor 2000 is not offered again");
	check(missingReleasePackages(r, "0.1.0", "").empty(),
		"a newer release is installed as a whole-desktop update, not just Executor 2000");
	check(r.name == "ZacOS 9 0.2.0" && r.notes == "Global menus.", "title and notes are kept");

	Release old = parseRelease(R"({"tag_name":"v1.0.0","assets":[
		{"name":"zacos9_1.0.0_amd64.deb","browser_download_url":"https://example.com/zacos9_1.0.0_amd64.deb"}]})",
		"amd64");
	check(old.valid && old.packages.size() == 1,
		"a release before the split has only the metapackage");
	check(missingReleasePackages(old, "1.0.0", "").empty(),
		"a release without Executor 2000 has no missing package to offer");
	check(!parseRelease(R"({"tag_name":"v1.0.0","assets":[
		{"name":"zacos9-session_1.0.0_amd64.deb","browser_download_url":"https://example.com/zacos9-session_1.0.0_amd64.deb"}]})",
		"amd64").valid, "a release without the metapackage is refused");

	check(!parseRelease(RELEASE, "i386").valid, "no package for this architecture: not valid");
	check(!parseRelease("not json", "amd64").valid, "broken JSON: not valid");
	check(!parseRelease(R"({"tag_name":"v1.0; rm -rf /","assets":[]})", "amd64").valid,
		"a tag that isn't a Debian version is refused");
	check(!parseRelease(R"({"tag_name":"v1.0","assets":[{"name":"zacos9_1.0_amd64.deb",
		"browser_download_url":"http://example.com/zacos9_1.0_amd64.deb"}]})", "amd64").valid,
		"a package that isn't served over https is refused");

	/* ---- the same release through github.com (no API quota) ---- */
	qunsetenv("ZACOS9_UPDATE_REPO");
	check(updateAtomUrl() ==
		"https://github.com/chromasystemprofessional/Zac-OS-9/releases.atom",
		"the fallback release feed is the repository's on github.com");
	check(updateAssetsUrl("v1.0.0") ==
		"https://github.com/chromasystemprofessional/Zac-OS-9/releases/expanded_assets/v1.0.0",
		"the fallback asset list is the release's own page");
	check(updateSumsUrl("v1.0.0") ==
		"https://github.com/chromasystemprofessional/Zac-OS-9/releases/download/v1.0.0/SHA256SUMS",
		"the fallback checksums are the release's own SHA256SUMS");

	const char ATOM[] = R"XML(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom" xml:lang="en-US">
  <title>Release notes from Zac-OS-9</title>
  <link type="text/html" rel="alternate" href="https://github.com/o/r/releases"/>
  <entry>
    <id>tag:github.com,2008:Repository/1/v0.2.0</id>
    <link rel="alternate" type="text/html" href="https://github.com/o/r/releases/tag/v0.2.0"/>
    <title>ZacOS 9 0.2.0</title>
    <content type="html">&lt;p&gt;Icons stay &amp;amp; windows keep their places&lt;/p&gt;
&lt;ul&gt;&lt;li&gt;Security is new&lt;/li&gt;&lt;li&gt;Files open &amp;#39;faster&amp;#39;&lt;/li&gt;&lt;/ul&gt;</content>
  </entry>
  <entry>
    <link rel="alternate" href="https://github.com/o/r/releases/tag/v0.1.0"/>
    <title>ZacOS 9 0.1.0</title>
  </entry>
</feed>)XML";
	const Release atom = parseReleaseAtom(ATOM);
	check(atom.valid && atom.version == "0.2.0" && atom.tag == "v0.2.0",
		"the release feed's newest entry gives the version and tag");
	check(atom.name == "ZacOS 9 0.2.0", "with its title");
	check(atom.notes.contains("Icons stay & windows keep their places") &&
		atom.notes.contains("• Security is new") && atom.notes.contains("Files open 'faster'"),
		"its notes are HTML turned into the plain text What's New draws");
	check(atom.packages.empty(), "the feed names no packages: the release page does");
	check(!parseReleaseAtom("<feed></feed>").valid, "an empty feed is no release");
	check(!parseReleaseAtom(R"(<feed><entry><link rel="alternate"
		href="https://github.com/o/r/releases/tag/nightly"/></entry></feed>)").valid,
		"a tag that isn't a Debian version is refused");
	check(!parseReleaseAtom("not xml").valid, "a broken feed is no release");
	const Release fork = parseReleaseAtom(R"(<feed><entry><link rel="alternate")"
		R"( href="https://github.com/o/r/releases/tag/v1.18.46%2Bja1"/></entry></feed>)");
	check(fork.valid && fork.version == "1.18.46+ja1" && fork.tag == "v1.18.46%2Bja1",
		"a fork's +tag stays encoded for its URL and decoded for dpkg");

	const char ASSETS[] = R"HTML(<div class="Box">
<a href="/o/r/releases/download/v0.2.0/SHA256SUMS">SHA256SUMS</a>
<a href="/o/r/releases/download/v0.2.0/zacos9-dbgsym_0.2.0_amd64.deb">debug symbols</a>
<a href="/o/r/releases/download/v0.2.0/zacos9_0.2.0_arm64.deb">arm64</a>
<a href="/o/r/releases/download/v0.2.0/zacos9_0.2.0_amd64.deb">zacos9</a>
<a href="/o/r/releases/download/v0.2.0/zacos9-session_0.2.0_amd64.deb">session</a>
<a href="/o/r/releases/download/v0.2.0/zacos9-greeter_0.2.0_amd64.deb">greeter</a>
<a href="/o/r/releases/download/v0.2.0/zacos9-executor_0.2.0_amd64.deb">executor</a>
<a href="/o/r/releases/download/v0.2.0/zacos9-claris-emailer_0.1.0_amd64.deb">claris</a>
<a href="/o/r/releases/download/v0.2.0/zacos9-claris-emailer_amd64.deb">stable alias</a>
</div>)HTML";
	const auto assets = parseReleaseAssets(ASSETS, "amd64");
	check(assets.size() == 5, "the release page's assets are filtered like the API's");
	check(assets.size() == 5 && assets[0].name == "zacos9_0.2.0_amd64.deb" &&
		assets[1].name == "zacos9-session_0.2.0_amd64.deb" &&
		assets[2].name == "zacos9-greeter_0.2.0_amd64.deb" &&
		assets[3].name == "zacos9-executor_0.2.0_amd64.deb" &&
		assets[4].name == "zacos9-claris-emailer_0.1.0_amd64.deb",
		"the metapackage first, then what it needs, Executor 2000, and not the debug symbols or stable alias");
	check(!assets.empty() && assets[0].url ==
		"https://github.com/o/r/releases/download/v0.2.0/zacos9_0.2.0_amd64.deb",
		"each asset keeps its own download URL");
	check(parseReleaseAssets(ASSETS, "i386").empty(), "no package for this architecture: none");
	check(parseReleaseAssets(R"(<a href="/o/r/releases/download/v1/zacos9-session_1_amd64.deb">)", "amd64").empty(),
		"a page without the metapackage is not a release to install");

	const QByteArray sums =
		"37c19af3b057c627a86e4f70dfeb031d769067cba139c6fa2208f14697cb15cf  zacos9-claris-emailer_0.1.0_amd64.deb\n"
		"4E9AC7B5D21BC6EF217FF6172A561D35C5BEE839B17A2522C325BBB30C9D2B40  zacos9-greeter_0.2.0_amd64.deb\n";
	check(releaseSha256(sums, "zacos9-greeter_0.2.0_amd64.deb") ==
		"4e9ac7b5d21bc6ef217ff6172a561d35c5bee839b17a2522c325bbb30c9d2b40",
		"the release's SHA256SUMS gives a package's hash, in lower case");
	check(releaseSha256(sums, "zacos9_0.2.0_amd64.deb").isEmpty(), "an unlisted package has no hash");
	check(releaseSha256("abc  *zacos9_0.2.0_amd64.deb\n", "zacos9_0.2.0_amd64.deb") == "abc",
		"sha256sum's binary-mode star is not part of the name");
	check(releaseSha256("", "zacos9_0.2.0_amd64.deb").isEmpty(), "no SHA256SUMS: no hash");

	/* ---- apt's simulation ---- */
	const QString sim =
		"Reading package lists...\n"
		"Inst libfoo1 [1.2-1] (1.2-2 Debian-Security:13/stable-security [amd64])\n"
		"Inst linux-image-6.12.9-amd64 (6.12.9-1 Debian:13.1/stable [amd64])\n"
		"Conf libfoo1 (1.2-2 Debian-Security:13/stable-security [amd64])\n";
	const auto ups = parseAptSimulation(sim);
	check(ups.size() == 2, "two Inst lines, two updates (Conf lines aren't counted)");
	check(ups.size() == 2 && ups[0].package == "libfoo1" && ups[0].from == "1.2-1" &&
		ups[0].to == "1.2-2", "an upgrade has its old and new versions");
	check(ups.size() == 2 && ups[1].from.isEmpty() && ups[1].to == "6.12.9-1",
		"a new package has no old version");
	check(parseAptSimulation("0 upgraded, 0 newly installed.\n").empty(), "nothing to do: no updates");

	/* ---- whether "no Debian updates" can be believed ---- */
	check(debianCheckProblem(0, 0, QString()).isEmpty(), "fresh lists and a simulation that worked: believed");
	check(debianCheckProblem(1, 0, QString()).contains("last time"),
		"lists that couldn't be fetched: as of the last time");
	check(debianCheckProblem(0, 100, "E: Could not open lock file") ==
		"Couldn’t look for Debian updates: E: Could not open lock file.",
		"a simulation that failed: why, from apt");
	check(debianCheckProblem(-1, -1, QString()) == "Couldn’t look for Debian updates: apt didn’t finish.",
		"apt that didn't start: a failure, not an empty list");

	/* ---- installed ZacOS extras ---- */
	const auto extras = parseInstalledExtras(
		"zacos9-extra-steam\tinstall ok installed\t0.1.1\n"
		"zacos9-extra-nightmode\tdeinstall ok config-files\t0.1.6\n"
		"zacos9\tinstall ok installed\t1.7.1\n"
		"zacos9-extra-hue\tinstall ok installed\t0.1.2\n");
	check(extras.size() == 2 && extras[0].package == "zacos9-extra-steam" &&
		extras[0].extra == "steam" && extras[0].version == "0.1.1" &&
		extras[1].extra == "hue" && extras[1].version == "0.1.2",
		"only installed ZacOS extras are updated, with their versions");
	check(parseInstalledExtras("").empty(), "no extras: nothing to update");

	/* ---- Debian version order ---- */
	check(versionNewer("0.2.0", "0.0.1"), "0.2.0 is newer than 0.0.1");
	check(!versionNewer("0.0.1", "0.0.1"), "the same version isn't newer");
	check(versionNewer("0.10.0", "0.9.0"), "0.10.0 is newer than 0.9.0 (not a string comparison)");
	check(!versionNewer("0.2.0~rc1", "0.2.0"), "a ~rc comes before its release");
	check(versionNewer("0.1", ""), "anything is newer than not installed");
	check(!versionNewer("", "0.1"), "nothing is never newer");

	/* ---- What's New, once per version ---- */
	check(whatsnewShouldShow("1.7.0", ""), "a version with nothing seen shows");
	check(whatsnewShouldShow("1.7.0", "1.6.3"), "a newer version shows");
	check(!whatsnewShouldShow("1.6.3", "1.6.3"), "the seen version doesn't show again");
	check(!whatsnewShouldShow("1.6.3", "1.7.0"), "an older install than seen doesn't show");
	check(!whatsnewShouldShow("", ""), "nothing installed never shows");
	check(whatsnewNotesFile("1.7.0").endsWith("/1.7.0.txt"), "the notes file is named for the version");
	check(zacosSessionAllowed("ZacOS9"), "a ZacOS 9 session shows the notes");
	check(zacosSessionAllowed("ZacOS9:GNOME"), "a colon-separated desktop list finds ZacOS 9");
	check(!zacosSessionAllowed("LXQt"), "an LXQt session does not show ZacOS notes");
	check(!zacosSessionAllowed(""), "an unidentified session does not show them");

	QTextStream(stdout) << (fails ? "FAILED\n" : "all passed\n");
	return fails ? 1 : 0;
}
