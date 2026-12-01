/*
 * Settings and shared data: desktop.conf values are read back, and the
 * sounds are found from a build tree.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "settings.h"

static int fails;

static void check(bool ok, const char *what) {
	printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

int main(void) {
	char dir[] = "/tmp/zacos9-settings-XXXXXX";
	if (!mkdtemp(dir)) {
		return 1;
	}
	char sub[256], conf[300];
	snprintf(sub, sizeof(sub), "%s/zacos9", dir);
	mkdir(sub, 0700);
	snprintf(conf, sizeof(conf), "%s/desktop.conf", sub);
	FILE *f = fopen(conf, "w");
	fputs("[General]\npattern = ocean-ripple\nalert-sound=glass\n", f);
	fclose(f);
	setenv("XDG_CONFIG_HOME", dir, 1);

	char v[64];
	check(pl_setting("pattern", v, sizeof(v)) && strcmp(v, "ocean-ripple") == 0,
		"pattern = ocean-ripple (spaces around =)");
	check(pl_setting("alert-sound", v, sizeof(v)) && strcmp(v, "glass") == 0, "alert-sound=glass");
	check(!pl_setting("missing", v, sizeof(v)), "an unset key reads as unset");

	/* Labels: the defaults, then the user's (Sniffer Preferences). */
	check(strcmp(pl_label_name(1), "Essential") == 0 && pl_label_color(2) == 0xFFDD0806 &&
		pl_label_color(0) == 0, "labels default to Mac OS's");
	pl_setting_set("label-names", "Urgent||Later");
	pl_setting_set("label-colors", "000000,nope,4600A5");
	check(strcmp(pl_label_name(1), "Urgent") == 0 && strcmp(pl_label_name(2), "Hot") == 0 &&
		strcmp(pl_label_name(3), "Later") == 0 && strcmp(pl_label_name(4), "Cool") == 0,
		"renamed labels; an empty name keeps the default");
	check(pl_label_color(1) == 0xFF000000 && pl_label_color(2) == 0xFFDD0806 &&
		pl_label_color(3) == 0xFF4600A5 && pl_label_color(7) == 0xFF562C05,
		"recoloured labels; a bad colour keeps the default");

	/* General Controls. */
	check(pl_menu_blinks() == 1 && pl_caret_blink_ms() == 1066,
		"menus blink once and the insertion point at medium by default");
	pl_setting_set("menu-blink", "0");
	pl_setting_set("caret-blink", "534");
	check(pl_menu_blinks() == 0 && pl_caret_blink_ms() == 534, "Menu Blinking Off; a fast insertion point");
	pl_setting_set("menu-blink", "9");
	pl_setting_set("caret-blink", "5");
	check(pl_menu_blinks() == 3 && pl_caret_blink_ms() == 1066, "out-of-range values are kept in bounds");

	char wav[1200];
	snprintf(wav, sizeof(wav), "%s/sounds/platinum.wav", pl_data_dir());
	check(access(wav, R_OK) == 0, "the default alert sound is found");

	/* The Speech panel's voice and rate, as spd-say takes them. */
	const char *argv[10];
	char buf[128];
	int n = pl_speech_args(argv, buf, sizeof(buf));
	check(n == 2 && strcmp(argv[0], "spd-say") == 0 && strcmp(argv[1], "--") == 0 && !argv[2],
		"the default voice and rate add nothing");
	pl_setting_set("speech-voice", "en-gb");
	pl_setting_set("speech-rate", "250");
	n = pl_speech_args(argv, buf, sizeof(buf));
	check(n == 6 && strcmp(argv[1], "-y") == 0 && strcmp(argv[2], "en-gb") == 0 &&
		strcmp(argv[3], "-r") == 0 && strcmp(argv[4], "100") == 0 && strcmp(argv[5], "--") == 0,
		"a chosen voice and rate (kept within -100..100)");
	check(!pl_speech_modern(), "Classic speech by default");
	pl_setting_set("speech-voice-classic", "en-gb-x-rp");
	n = pl_speech_args(argv, buf, sizeof(buf));
	check(n == 6 && strcmp(argv[2], "en-gb-x-rp") == 0,
		"the Classic key wins over the previous single voice");
	pl_setting_set("speech-kind", "modern");
	pl_setting_set("speech-voice-modern", "slt");
	n = pl_speech_args(argv, buf, sizeof(buf));
	check(pl_speech_modern() && n == 8 && strcmp(argv[1], "-o") == 0 &&
		strcmp(argv[2], "rhvoice") == 0 && strcmp(argv[3], "-y") == 0 &&
		strcmp(argv[4], "slt") == 0 && strcmp(argv[7], "--") == 0,
		"the Modern list speaks through the rhvoice module");
	pl_setting_set("speech-kind", NULL);
	n = pl_speech_args(argv, buf, sizeof(buf));
	check(!pl_speech_modern() && strcmp(argv[2], "en-gb-x-rp") == 0,
		"back to Classic afterwards");
	check(!pl_speech_neural(), "not Neural by default");
	pl_setting_set("speech-kind", "neural");
	pl_setting_set("speech-voice-neural", "en_US-amy-medium");
	n = pl_speech_args(argv, buf, sizeof(buf));
	check(pl_speech_neural() && n == 8 && strcmp(argv[1], "-o") == 0 &&
		strcmp(argv[2], "piper") == 0 && strcmp(argv[3], "-y") == 0 &&
		strcmp(argv[4], "en_US-amy-medium") == 0 && strcmp(argv[7], "--") == 0,
		"the Neural list speaks through the piper module");
	check(!pl_talking_alerts(), "Talking Alerts are off by default");
	pl_setting_set("talking-alerts", "true");
	check(pl_talking_alerts(), "and on when chosen");

	/* A package build compiles a fixed path; a build-tree run points at its
	 * own checkout through ZACOS9_SOURCE (the isolated test setup does this). */
	setenv("ZACOS9_SOURCE", "/tmp/zacos9-source", 1);
	check(strcmp(pl_source_dir(), "/tmp/zacos9-source") == 0,
		"ZACOS9_SOURCE overrides the compiled source tree");

	unlink(conf);
	rmdir(sub);
	rmdir(dir);
	printf("%d failure%s\n", fails, fails == 1 ? "" : "s");
	return fails ? 1 : 0;
}
