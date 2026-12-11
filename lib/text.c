#include <stdbool.h>
#include <cairo.h>
#include <cairo-ft.h>
#include <fontconfig/fontconfig.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "draw.h"
#include "font.h"
#include "pfont.h"
#include "text.h"
#include "theme.h"
#include "shaping.h"
#include "settings.h"

#include "fonts_data.h"

/*
 * Text is drawn with our own bitmap fonts (assets/fonts), which carry the
 * measured Mac OS 8 metrics. A character they don't have (an accented letter
 * outside Latin-1, a Greek or Cyrillic name, Japanese kana and kanji) falls
 * back to a non-antialiased outline glyph, sized to sit on the same baseline.
 * Fontconfig finds the face: DejaVu Sans for European scripts, a Japanese
 * face (fonts-noto-cjk) for CJK. docs/i18n.md has the rules.
 */

struct style {
	const struct pl_bitmap_font *font;
	bool italic;
	/* Fallback TrueType face for missing characters. */
	double fallback_px;
	bool fallback_bold;
	int quarters; /* a 1.25x, 1.5x or 1.75x screen's font (5, 6, 7); 0 at 1x */
};

static struct style styles[] = {
	[PL_FONT_SYSTEM] = { &font_system, false, 12.0, true, 0 },
	[PL_FONT_VIEWS] = { &font_views, false, 11.0, false, 0 },
	[PL_FONT_VIEWS_ITALIC] = { &font_views, true, 11.0, false, 0 },
};

/* The fonts for 1.25x, 1.5x and 1.75x screens, by quarters - 5. */
static const struct style scaled_styles[3][3] = {
	{
		[PL_FONT_SYSTEM] = { &font_system_125, false, 15.0, true, 5 },
		[PL_FONT_VIEWS] = { &font_views_125, false, 13.75, false, 5 },
		[PL_FONT_VIEWS_ITALIC] = { &font_views_125, true, 13.75, false, 5 },
	},
	{
		[PL_FONT_SYSTEM] = { &font_system_150, false, 18.0, true, 6 },
		[PL_FONT_VIEWS] = { &font_views_150, false, 16.5, false, 6 },
		[PL_FONT_VIEWS_ITALIC] = { &font_views_150, true, 16.5, false, 6 },
	},
	{
		[PL_FONT_SYSTEM] = { &font_system_175, false, 21.0, true, 7 },
		[PL_FONT_VIEWS] = { &font_views_175, false, 19.25, false, 7 },
		[PL_FONT_VIEWS_ITALIC] = { &font_views_175, true, 19.25, false, 7 },
	},
};

/* ---- theme window-chrome fonts ---------------------------------------------- */

/* The extractor rasterizes the theme's own faces (fonts/theme-*.pfont)
 * from its TrueType at the text sizes, each at 1x and the fractional
 * scales; while a theme is active the chrome uses them instead of the
 * built-in bitmaps. A file they lack (or a broken one) falls back per
 * glyph at draw time, so partial coverage stays readable. */
static const int theme_sizes[2][4] = {
	{ 12, 15, 18, 21 }, /* system */
	{ 11, 14, 17, 19 }, /* views */
};
static const char *theme_roles[2] = { "system", "views" };

struct theme_pfont {
	char *path; /* resolved file, or NULL when absent/broken */
	struct timespec mtime;
	off_t size;
	struct pl_bitmap_font *font; /* NULL when the slot holds nothing usable */
};

static struct theme_pfont theme_pfonts[2][4];

static void theme_pfont_free(struct pl_bitmap_font *f) {
	if (!f) {
		return;
	}
	free((void *)f->glyphs);
	free((void *)f->rows);
	free((void *)f->name);
	free(f);
}

static void theme_slot_clear(int family, int scale) {
	free(theme_pfonts[family][scale].path);
	theme_pfonts[family][scale].path = NULL;
	theme_pfonts[family][scale].mtime = (struct timespec){ 0 };
	theme_pfonts[family][scale].size = 0;
	theme_pfont_free(theme_pfonts[family][scale].font);
	theme_pfonts[family][scale].font = NULL;
}

/* First code point of a NUL-terminated token; -1 unless it is exactly one. */
static uint32_t next_cp(const char **s);
static int token_cp(const char *token) {
	const char *s = token;
	uint32_t cp = next_cp(&s);
	if (cp == 0xFFFD && strcmp(token, "\xEF\xBF\xBD") != 0) {
		return -1;
	}
	return *s ? -1 : (int)cp;
}

static int glyph_cmp(const void *a, const void *b) {
	const struct pl_glyph *ga = a, *gb = b;
	return ga->cp < gb->cp ? -1 : ga->cp > gb->cp;
}

/* Parse a .pfont file (assets/fonts format) into a heap font. NULL on any
 * failure; a file with some bad glyphs still loads the good ones. */
static struct pl_bitmap_font *parse_pfont(const char *path) {
	FILE *f = fopen(path, "r");
	if (!f) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	rewind(f);
	if (size <= 0 || size > 1024 * 1024) {
		fclose(f);
		return NULL;
	}
	char *text = malloc((size_t)size + 1);
	if (!text) {
		fclose(f);
		return NULL;
	}
	if (fread(text, 1, (size_t)size, f) != (size_t)size) {
		free(text);
		fclose(f);
		return NULL;
	}
	text[size] = '\0';
	fclose(f);

	int height = 0, baseline = -1;
	char *name = NULL;
	struct pl_glyph *glyphs = NULL;
	int nglyphs = 0, capglyphs = 0;
	char **rowstrings = NULL;
	int nrows = 0, caprows = 0;
	/* Pending glyph (or mark, when pending_mark) its rows belong to. */
	bool pending = false, pending_mark = false;
	uint32_t pending_cp = 0;
	int pending_adv = 0, pending_top = 0;
	int pending_first = 0; /* index into rowstrings of its first row */

	struct pl_bitmap_font *fail = NULL;
#define PFONT_FAIL() do { \
		free(text); free(name); free(glyphs); \
		if (rowstrings) { for (int _i = 0; _i < nrows; _i++) free(rowstrings[_i]); free(rowstrings); } \
		return fail; \
	} while (0)

	char *lsave = NULL;
	for (char *line = strtok_r(text, "\n", &lsave); line;
			line = strtok_r(NULL, "\n", &lsave)) {
		size_t len = strlen(line);
		while (len && (line[len - 1] == '\r')) {
			line[--len] = '\0';
		}
		char *stripped = line;
		while (*stripped == ' ' || *stripped == '\t') {
			stripped++;
		}
		if (!*stripped || *stripped == ';') {
			continue;
		}
		bool is_row = true;
		for (const char *p = stripped; *p; p++) {
			if (*p != '#' && *p != '.') {
				is_row = false;
				break;
			}
		}
		if (is_row) {
			if (!pending || pending_mark) {
				continue;
			}
			if (nrows >= caprows) {
				int ncap = caprows ? caprows * 2 : 64;
				char **nr = realloc(rowstrings, sizeof(*nr) * (size_t)ncap);
				if (!nr) {
					PFONT_FAIL();
				}
				rowstrings = nr;
				caprows = ncap;
			}
			rowstrings[nrows] = strdup(stripped);
			if (!rowstrings[nrows]) {
				PFONT_FAIL();
			}
			nrows++;
			continue;
		}
		/* A new directive ends the pending glyph: keep it when its shape
		 * is sane (advance, row count, no duplicate). Whether it fits
		 * the line box is checked at the end, so the header may come
		 * in any order. */
		if (pending && !pending_mark) {
			int count = nrows - pending_first;
			bool ok = pending_adv > 0 && pending_adv <= 32 && count > 0 && count <= 255 &&
				pending_top >= -128 && pending_top <= 127;
			if (ok) {
				for (int i = 0; i < nglyphs; i++) {
					if (glyphs[i].cp == pending_cp) {
						ok = false;
						break;
					}
				}
			}
			if (ok) {
				if (nglyphs >= capglyphs) {
					int ncap = capglyphs ? capglyphs * 2 : 64;
					struct pl_glyph *ng = realloc(glyphs, sizeof(*ng) * (size_t)ncap);
					if (!ng) {
						PFONT_FAIL();
					}
					glyphs = ng;
					capglyphs = ncap;
				}
				glyphs[nglyphs].cp = pending_cp;
				glyphs[nglyphs].top = (int8_t)pending_top;
				glyphs[nglyphs].advance = (uint8_t)pending_adv;
				glyphs[nglyphs].rows = (uint8_t)count;
				glyphs[nglyphs].first = (uint16_t)pending_first;
				nglyphs++;
			} else {
				for (int i = pending_first; i < nrows; i++) {
					free(rowstrings[i]);
				}
				nrows = pending_first;
			}
		}
		pending = false;
		pending_mark = false;

		char *words[5];
		int nwords = 0;
		char *wsave = NULL;
		for (char *w = strtok_r(stripped, " \t", &wsave); w && nwords < 5;
				w = strtok_r(NULL, " \t", &wsave)) {
			words[nwords++] = w;
		}
		/* NB: strtok_r on `stripped` has its own save pointer, so the
		 * outer line loop above is unaffected. */
		if (nwords == 0) {
			continue;
		}
		if (strcmp(words[0], "char") == 0) {
			if (nwords != 4) {
				continue;
			}
			uint32_t cp;
			if (strcmp(words[1], "space") == 0) {
				cp = 32;
			} else if (strncmp(words[1], "U+", 2) == 0) {
				char *end = NULL;
				unsigned long v = strtoul(words[1] + 2, &end, 16);
				if (!end || *end || v == 0 || v > 0x10FFFF) {
					continue;
				}
				cp = (uint32_t)v;
			} else {
				int v = token_cp(words[1]);
				if (v < 0) {
					continue;
				}
				cp = (uint32_t)v;
			}
			pending = true;
			pending_cp = cp;
			pending_adv = atoi(words[2]);
			pending_top = atoi(words[3]);
			pending_first = nrows;
		} else if (strcmp(words[0], "mark") == 0) {
			pending = true;
			pending_mark = true;
			pending_first = nrows;
		} else if (strcmp(words[0], "font") == 0) {
			/* Name runs to end of line; strtok ate spaces, so rejoined
			 * with single spaces (good enough for debugging). */
			free(name);
			size_t nlen = 0;
			for (int i = 1; i < nwords; i++) {
				nlen += strlen(words[i]) + 1;
			}
			name = malloc(nlen + 1);
			if (!name) {
				PFONT_FAIL();
			}
			name[0] = '\0';
			for (int i = 1; i < nwords; i++) {
				if (i > 1) {
					strcat(name, " ");
				}
				strcat(name, words[i]);
			}
		} else if (nwords == 2) {
			int v = atoi(words[1]);
			if (strcmp(words[0], "height") == 0) {
				height = v;
			} else if (strcmp(words[0], "baseline") == 0) {
				baseline = v;
			}
		}
	}
	/* Flush a trailing glyph (same shape checks as above). */
	if (pending && !pending_mark) {
		int count = nrows - pending_first;
		bool ok = pending_adv > 0 && pending_adv <= 32 && count > 0 && count <= 255 &&
			pending_top >= -128 && pending_top <= 127;
		if (ok) {
			for (int i = 0; i < nglyphs; i++) {
				if (glyphs[i].cp == pending_cp) {
					ok = false;
					break;
				}
			}
		}
		if (ok) {
			if (nglyphs >= capglyphs) {
				int ncap = capglyphs ? capglyphs * 2 : 64;
				struct pl_glyph *ng = realloc(glyphs, sizeof(*ng) * (size_t)ncap);
				if (!ng) {
					PFONT_FAIL();
				}
				glyphs = ng;
				capglyphs = ncap;
			}
			glyphs[nglyphs].cp = pending_cp;
			glyphs[nglyphs].top = (int8_t)pending_top;
			glyphs[nglyphs].advance = (uint8_t)pending_adv;
			glyphs[nglyphs].rows = (uint8_t)count;
			glyphs[nglyphs].first = (uint16_t)pending_first;
			nglyphs++;
		} else {
			for (int i = pending_first; i < nrows; i++) {
				free(rowstrings[i]);
			}
			nrows = pending_first;
		}
	} else if (pending && pending_mark) {
		for (int i = pending_first; i < nrows; i++) {
			free(rowstrings[i]);
		}
		nrows = pending_first;
	}
	free(text);

	if (height <= 0 || height > 256 || baseline < 0 || baseline >= height || nglyphs == 0) {
		free(name);
		free(glyphs);
		for (int i = 0; i < nrows; i++) {
			free(rowstrings[i]);
		}
		free(rowstrings);
		return NULL;
	}
	qsort(glyphs, (size_t)nglyphs, sizeof(*glyphs), glyph_cmp);
	uint32_t *rows = calloc((size_t)nrows, sizeof(*rows));
	if (!rows) {
		free(name);
		free(glyphs);
		for (int i = 0; i < nrows; i++) {
			free(rowstrings[i]);
		}
		free(rowstrings);
		return NULL;
	}
	/* Rows were stored per glyph in file order; repack in sorted order,
	 * dropping glyphs outside the line box (an accent above the ascent:
	 * the fallback face covers them, as build_fonts.py does). */
	uint32_t *packed = calloc((size_t)nrows, sizeof(*packed));
	uint16_t *remap = malloc(sizeof(*remap) * (size_t)nglyphs);
	if (!packed || !remap) {
		free(name);
		free(glyphs);
		free(rows);
		free(packed);
		free(remap);
		for (int i = 0; i < nrows; i++) {
			free(rowstrings[i]);
		}
		free(rowstrings);
		return NULL;
	}
	int at = 0, kept = 0;
	for (int i = 0; i < nglyphs; i++) {
		int top = glyphs[i].top, count = glyphs[i].rows;
		if (top < -baseline || top + count - 1 > height - baseline - 1) {
			continue;
		}
		if (kept != i) {
			glyphs[kept] = glyphs[i];
		}
		remap[kept] = (uint16_t)at;
		int first = glyphs[kept].first;
		for (int r = 0; r < count; r++) {
			const char *s = rowstrings[first + r];
			uint32_t bits = 0;
			for (int x = 0; x < glyphs[kept].advance && s[x]; x++) {
				if (s[x] == '#') {
					bits |= 1u << x;
				}
			}
			packed[at++] = bits;
		}
		kept++;
	}
	if (kept == 0) {
		free(name);
		free(glyphs);
		free(rows);
		free(packed);
		free(remap);
		for (int i = 0; i < nrows; i++) {
			free(rowstrings[i]);
		}
		free(rowstrings);
		return NULL;
	}
	nglyphs = kept;
	for (int i = 0; i < nglyphs; i++) {
		glyphs[i].first = remap[i];
	}
	free(remap);
	for (int i = 0; i < nrows; i++) {
		free(rowstrings[i]);
	}
	free(rowstrings);
	free(rows);

	struct pl_bitmap_font *font = malloc(sizeof(*font));
	if (!font) {
		free(name);
		free(glyphs);
		free(packed);
		return NULL;
	}
	font->name = name ? name : strdup("theme");
	font->height = height;
	font->baseline = baseline;
	font->glyphs = glyphs;
	font->n = nglyphs;
	font->rows = packed;
	return font;
#undef PFONT_FAIL
}

/* The theme's font for a family/scale, or NULL (built-in holds). Reloads
 * when the bundle changes or the file is replaced. */
static const struct pl_bitmap_font *theme_font(int family, int scale) {
	char relative[64];
	snprintf(relative, sizeof(relative), "fonts/theme-%s-%d.pfont",
		theme_roles[family], theme_sizes[family][scale]);
	char path[4096];
	if (!zac_theme_asset(relative, path, sizeof(path))) {
		theme_slot_clear(family, scale);
		return NULL;
	}
	struct stat st;
	if (stat(path, &st) != 0) {
		theme_slot_clear(family, scale);
		return NULL;
	}
	struct theme_pfont *slot = &theme_pfonts[family][scale];
	if (slot->path && strcmp(slot->path, path) == 0 &&
			slot->mtime.tv_sec == st.st_mtim.tv_sec &&
			slot->mtime.tv_nsec == st.st_mtim.tv_nsec && slot->size == st.st_size) {
		return slot->font;
	}
	theme_slot_clear(family, scale);
	slot->font = parse_pfont(path);
	slot->path = strdup(path);
	if (!slot->path) {
		theme_pfont_free(slot->font);
		slot->font = NULL;
		return NULL;
	}
	slot->mtime = st.st_mtim;
	slot->size = st.st_size;
	return slot->font;
}

/* The effective style: the built-in metrics with the theme's bitmap
 * swapped in when the bundle supplies one. */
static bool outline_text(void);

/* Outline text at a scale: the 1x style's line box and sizes, scaled, with
 * no bitmap letters at all. Any scale, whole or fractional, up to 4x. */
#define MAX_QUARTERS 16
static void outline_style_for(enum pl_font font, int quarters, struct style *out) {
	static struct pl_bitmap_font boxes[3][MAX_QUARTERS + 1];
	*out = styles[font];
	const int family = font == PL_FONT_SYSTEM ? 0 : 1;
	const struct pl_bitmap_font *themed = theme_font(family, 0);
	const struct pl_bitmap_font *base = themed ? themed : styles[font].font;
	struct pl_bitmap_font *box = &boxes[font][quarters];
	box->name = base->name;
	box->height = (base->height * quarters + 2) / 4;
	box->baseline = (base->baseline * quarters + 2) / 4;
	box->glyphs = NULL;
	box->n = 0;
	box->rows = NULL;
	out->font = box;
	out->fallback_px = styles[font].fallback_px * quarters / 4.0;
	out->quarters = quarters;
}

static void style_for(enum pl_font font, int quarters, struct style *out) {
	if (quarters > 4 && quarters <= MAX_QUARTERS && outline_text()) {
		outline_style_for(font, quarters, out);
		return;
	}
	const struct style *base;
	int scale;
	if (quarters >= 5 && quarters <= 7) {
		base = &scaled_styles[quarters - 5][font];
		scale = quarters - 4;
	} else {
		base = &styles[font];
		scale = 0;
	}
	*out = *base;
	int family = font == PL_FONT_SYSTEM ? 0 : 1;
	const struct pl_bitmap_font *themed = theme_font(family, scale);
	if (themed) {
		out->font = themed;
	}
}
/* QuickDraw-style italic: rows shift right one pixel per two rows above
 * the baseline (and left below it); on a scaled font's rows, as its 1x
 * rows there shift, scaled. */
static int italic_shift(int y, int quarters) {
	if (quarters) {
		return pl_snap(italic_shift(pl_unsnap(y, quarters), 0), quarters);
	}
	return y <= 0 ? (-y) / 2 : -((y + 1) / 2);
}

static const struct pl_glyph *find_glyph(const struct pl_bitmap_font *f, uint32_t cp) {
	int lo = 0, hi = f->n - 1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		if (f->glyphs[mid].cp == cp) {
			return &f->glyphs[mid];
		}
		if (f->glyphs[mid].cp < cp) {
			lo = mid + 1;
		} else {
			hi = mid - 1;
		}
	}
	return NULL;
}

/* Next code point of a UTF-8 string; invalid bytes come back as U+FFFD. */
static uint32_t next_cp(const char **s) {
	const unsigned char *p = (const unsigned char *)*s;
	uint32_t cp;
	int extra;
	if (p[0] < 0x80) {
		cp = p[0];
		extra = 0;
	} else if ((p[0] & 0xE0) == 0xC0) {
		cp = p[0] & 0x1F;
		extra = 1;
	} else if ((p[0] & 0xF0) == 0xE0) {
		cp = p[0] & 0x0F;
		extra = 2;
	} else if ((p[0] & 0xF8) == 0xF0) {
		cp = p[0] & 0x07;
		extra = 3;
	} else {
		*s += 1;
		return 0xFFFD;
	}
	for (int i = 1; i <= extra; i++) {
		if ((p[i] & 0xC0) != 0x80) {
			*s += i;
			return 0xFFFD;
		}
		cp = (cp << 6) | (p[i] & 0x3F);
	}
	*s += 1 + extra;
	return cp;
}

/* ---- fallback glyphs ------------------------------------------------------ */

/* A fallback face, and the characters it says it has. DejaVu Sans is asked
 * for first, so European letters keep their old look; a code point it lacks
 * is looked up in Fontconfig, which on a Japanese system finds Noto Sans CJK
 * JP. The charsets let later characters skip the Fontconfig query. */
struct fallback_face {
	char *family;
	FcCharSet *charset;
	bool bold;
};

#define FALLBACK_FACES_MAX 8
static struct fallback_face fallback_faces[FALLBACK_FACES_MAX];
static int fallback_face_count;
static bool fallback_faces_ready;

/* Kana, Han, CJK punctuation and full-width forms: scripts for which a
 * Japanese face is the right default. */
static bool cjk_cp(uint32_t cp) {
	return (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
		(cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFFEF) ||
		(cp >= 0x20000 && cp <= 0x2FA1F) || (cp >= 0x30000 && cp <= 0x3FFFF);
}

/* Arabic and its supplement/extended blocks: ask Fontconfig for an Arabic
 * face if the shaper could not load one. */
static bool arabic_cp(uint32_t cp) {
	return (cp >= 0x0600 && cp <= 0x06FF) || (cp >= 0x0750 && cp <= 0x077F) ||
		(cp >= 0x08A0 && cp <= 0x08FF) || (cp >= 0xFB50 && cp <= 0xFDFF) ||
		(cp >= 0xFE70 && cp <= 0xFEFF);
}

static void remember_face(const char *family, FcCharSet *charset, bool bold) {
	if (!charset || fallback_face_count >= FALLBACK_FACES_MAX) {
		if (charset) {
			FcCharSetDestroy(charset);
		}
		return;
	}
	struct fallback_face *face = &fallback_faces[fallback_face_count++];
	face->family = strdup(family);
	face->charset = charset;
	face->bold = bold;
}

/* Ask Fontconfig for a named face and remember what it actually matched. */
static void remember_family(const char *family, bool bold) {
	FcPattern *pat = FcPatternCreate();
	FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)family);
	FcPatternAddInteger(pat, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
	FcPatternAddBool(pat, FC_SCALABLE, FcTrue);
	FcConfigSubstitute(NULL, pat, FcMatchPattern);
	FcDefaultSubstitute(pat);
	FcResult result;
	FcPattern *match = FcFontMatch(NULL, pat, &result);
	FcPatternDestroy(pat);
	if (!match) {
		return;
	}
	FcCharSet *charset = NULL;
	FcChar8 *matched = NULL;
	if (FcPatternGetCharSet(match, FC_CHARSET, 0, &charset) == FcResultMatch &&
			FcPatternGetString(match, FC_FAMILY, 0, &matched) == FcResultMatch && matched) {
		remember_face((const char *)matched, FcCharSetCopy(charset), bold);
	}
	FcPatternDestroy(match);
}

/* Ask Fontconfig for a face that covers `cp`. FcFontMatch can return the
 * default face even when it lacks the character, so the sorted list is
 * searched for the first face whose charset really covers it. A CJK
 * character asks for a Japanese face first, then for any face at all, so a
 * Chinese or Korean font is better than a box. */
static const struct fallback_face *find_face(uint32_t cp, bool bold) {
	const char *langs[] = { cjk_cp(cp) ? "ja" : arabic_cp(cp) ? "ar" : NULL, NULL };
	for (size_t i = 0; i < sizeof(langs) / sizeof(langs[0]); i++) {
		if (i > 0 && !langs[0]) {
			break; /* not CJK: one query, without a language */
		}
		FcPattern *pat = FcPatternCreate();
		FcPatternAddInteger(pat, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
		FcPatternAddBool(pat, FC_SCALABLE, FcTrue);
		if (langs[i]) {
			FcPatternAddString(pat, FC_LANG, (const FcChar8 *)langs[i]);
		}
		FcConfigSubstitute(NULL, pat, FcMatchPattern);
		FcDefaultSubstitute(pat);
		FcResult result;
		FcFontSet *set = FcFontSort(NULL, pat, FcFalse, NULL, &result);
		FcPatternDestroy(pat);
		if (!set) {
			continue;
		}
		for (int f = 0; f < set->nfont; f++) {
			FcPattern *font = set->fonts[f];
			FcCharSet *charset = NULL;
			FcChar8 *family = NULL;
			if (FcPatternGetCharSet(font, FC_CHARSET, 0, &charset) != FcResultMatch ||
					!FcCharSetHasChar(charset, cp) ||
					FcPatternGetString(font, FC_FAMILY, 0, &family) != FcResultMatch ||
					!family) {
				continue;
			}
			const int before = fallback_face_count;
			remember_face((const char *)family, FcCharSetCopy(charset), bold);
			FcFontSetDestroy(set);
			return fallback_face_count > before ? &fallback_faces[before] : NULL;
		}
		FcFontSetDestroy(set);
	}
	return NULL;
}

/* Appearance ▸ Fonts (font-family, font-smoothing in desktop.conf) for the
 * desktop's own text. By default the bitmap letters draw the interface, as
 * ZacOS 9 always has, kana and kanji from an outline face. ui-text=outline
 * in desktop.conf (or ZACOS9_UI_TEXT=outline) draws every letter from the
 * outline face instead - the system font (system-font-family, else Noto
 * Sans CJK JP), smoothed unless "Smooth text in programs" is off - at the
 * screen's own pixels: the bitmap letters are crisp at 1x but are the 1x
 * picture enlarged at 2x and 3x, and Japanese, which has no bitmaps, never
 * quite matches them. */
struct text_prefs {
	char family[128];       /* kana, kanji and the rest (the Japanese font) */
	char latin_family[128]; /* every other letter, when chosen apart; else "" */
	bool smooth;
	bool outline;    /* every letter from the outline face, not only CJK */
	int bold_weight; /* Fontconfig weight for the (bold) system font */
	double system_px; /* the system font's size at 1x (12-15) */
};

/* system-font-weight in desktop.conf: how heavy the system font is. Noto Sans
 * CJK's Bold reads too heavy at menu sizes; Regular, as Mac OS 9's Osaka
 * menus were, is the default. Fontconfig takes the nearest weight a family
 * has (Medium and the rest come with fonts-noto-cjk-extra). */
static int cjk_weight_named(const char *name) {
	static const struct { const char *name; int weight; } weights[] = {
		{ "thin", FC_WEIGHT_THIN }, { "light", FC_WEIGHT_LIGHT },
		{ "demilight", FC_WEIGHT_DEMILIGHT }, { "regular", FC_WEIGHT_REGULAR },
		{ "medium", FC_WEIGHT_MEDIUM }, { "bold", FC_WEIGHT_BOLD },
		{ "black", FC_WEIGHT_BLACK },
	};
	for (size_t i = 0; i < sizeof(weights) / sizeof(weights[0]); i++) {
		if (strcmp(name, weights[i].name) == 0) {
			return weights[i].weight;
		}
	}
	return FC_WEIGHT_REGULAR;
}

static bool outline_text(void) {
	const char *env = getenv("ZACOS9_UI_TEXT");
	if (env && *env) {
		return strcmp(env, "outline") == 0;
	}
	char v[16];
	return pl_setting("ui-text", v, sizeof(v)) && strcmp(v, "outline") == 0;
}

bool pl_text_hires(void) {
	return outline_text();
}

int pl_redraw_quarters(int quarters) {
	if (quarters <= 4) {
		return 0;
	}
	if (quarters % 4) {
		return quarters;
	}
	return quarters <= MAX_QUARTERS && outline_text() ? quarters : 0;
}

static struct text_prefs text_prefs(void) {
	struct text_prefs p = { .smooth = true, .bold_weight = FC_WEIGHT_REGULAR, .system_px = 13 };
	char v[16];
	/* The system font's family, weight and size (desktop.conf), apart from
	 * the program font. The views font shares the family. */
	if (pl_setting("system-font-weight", v, sizeof(v))) {
		p.bold_weight = cjk_weight_named(v);
	}
	if (pl_setting("system-font-size", v, sizeof(v)) && atoi(v) >= 12 && atoi(v) <= 15) {
		p.system_px = atoi(v);
	}
	if (!pl_setting("system-font-family", p.family, sizeof(p.family)) || !p.family[0]) {
		snprintf(p.family, sizeof(p.family), "%s", "Noto Sans CJK JP");
	}
	/* The Latin font: Japanese typesetting often sets Latin letters in a
	 * face of their own. Empty: the Japanese font's own Latin letters. */
	if (!pl_setting("system-latin-family", p.latin_family, sizeof(p.latin_family))) {
		p.latin_family[0] = '\0';
	}
	if (pl_setting("font-smoothing", v, sizeof(v)) && strcmp(v, "false") == 0) {
		p.smooth = false;
	}
	p.outline = outline_text();
	return p;
}

/* ---- glyphs, cached --------------------------------------------------------- */

struct fallback {
	int width, advance;
	double advance_f; /* unrounded, for smoothed glyphs placed between pixels */
	uint8_t *mask;    /* the line box's height, `width` wide; pen at column 0 */
};

#define GLYPH_CACHE 4096
static struct cached_glyph {
	bool used;
	uint32_t cp;
	const void *face;
	int px64, h, baseline, frac4, flags;
	struct fallback fb;
} glyph_cache[GLYPH_CACHE];

static void glyph_cache_flush(void) {
	for (int i = 0; i < GLYPH_CACHE; i++) {
		if (glyph_cache[i].used) {
			free(glyph_cache[i].fb.mask);
		}
		glyph_cache[i].used = false;
	}
}

/* A chosen family's regular and bold faces, looked up again when the
 * choice changes: the Japanese font's, and the Latin font's. */
struct chosen {
	struct fallback_face faces[2];
	char family[128];
};
static struct chosen chosen_japanese, chosen_latin;

static const struct fallback_face *chosen_face_for(struct chosen *chosen, uint32_t cp, bool bold,
		const char *family) {
	if (!family[0]) {
		return NULL;
	}
	if (strcmp(family, chosen->family) != 0) {
		for (int i = 0; i < 2; i++) {
			free(chosen->faces[i].family);
			if (chosen->faces[i].charset) {
				FcCharSetDestroy(chosen->faces[i].charset);
			}
			chosen->faces[i] = (struct fallback_face){ 0 };
		}
		snprintf(chosen->family, sizeof(chosen->family), "%s", family);
		glyph_cache_flush(); /* cached glyphs are keyed by these faces */
	}
	struct fallback_face *face = &chosen->faces[bold ? 1 : 0];
	if (!face->family) {
		FcPattern *pat = FcPatternCreate();
		FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)family);
		FcPatternAddInteger(pat, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
		FcPatternAddBool(pat, FC_SCALABLE, FcTrue);
		FcPatternAddString(pat, FC_LANG, (const FcChar8 *)"ja");
		FcConfigSubstitute(NULL, pat, FcMatchPattern);
		FcDefaultSubstitute(pat);
		FcResult result;
		FcPattern *match = FcFontMatch(NULL, pat, &result);
		FcPatternDestroy(pat);
		FcCharSet *charset = NULL;
		FcChar8 *matched = NULL;
		face->bold = bold;
		/* An empty family marks "looked up"; a family that isn't installed
		 * matches some other face, which is fine: its charset decides. */
		face->family = strdup("");
		if (match && FcPatternGetCharSet(match, FC_CHARSET, 0, &charset) == FcResultMatch &&
				FcPatternGetString(match, FC_FAMILY, 0, &matched) == FcResultMatch && matched) {
			free(face->family);
			face->family = strdup((const char *)matched);
			face->charset = FcCharSetCopy(charset);
		}
		if (match) {
			FcPatternDestroy(match);
		}
	}
	return face->charset && FcCharSetHasChar(face->charset, cp) ? face : NULL;
}

static const struct fallback_face *fallback_face_for(uint32_t cp, bool bold,
		const struct text_prefs *prefs) {
	/* A Latin letter in the Latin font when one is chosen and has it; else
	 * (and kana and kanji always) the Japanese font. */
	if (prefs->outline && !cjk_cp(cp) && prefs->latin_family[0]) {
		const struct fallback_face *latin = chosen_face_for(&chosen_latin, cp, bold, prefs->latin_family);
		if (latin) {
			return latin;
		}
	}
	if (prefs->outline || cjk_cp(cp)) {
		const struct fallback_face *chosen = chosen_face_for(&chosen_japanese, cp, bold, prefs->family);
		if (chosen) {
			return chosen;
		}
	}
	if (!fallback_faces_ready) {
		fallback_faces_ready = true;
		remember_family("DejaVu Sans", false);
		remember_family("DejaVu Sans", true);
	}
	for (int i = 0; i < fallback_face_count; i++) {
		if (fallback_faces[i].bold == bold && fallback_faces[i].charset &&
				FcCharSetHasChar(fallback_faces[i].charset, cp)) {
			return &fallback_faces[i];
		}
	}
	const struct fallback_face *found = find_face(cp, bold);
	if (found) {
		return found;
	}
	/* Nothing covers it: DejaVu draws its .notdef box, as it always did. */
	for (int i = 0; i < fallback_face_count; i++) {
		if (fallback_faces[i].bold == bold) {
			return &fallback_faces[i];
		}
	}
	return fallback_face_count ? &fallback_faces[0] : NULL;
}

/* The face for a family at a Fontconfig weight and slant; cairo's own
 * selection only knows normal and bold, and searches Fontconfig every time. */
static cairo_font_face_t *weighted_face(const char *family, int weight, bool italic) {
	static struct { char *family; int weight; bool italic; cairo_font_face_t *face; } faces[16];
	static int next;
	for (int i = 0; i < 16; i++) {
		if (faces[i].face && faces[i].weight == weight && faces[i].italic == italic &&
				strcmp(faces[i].family, family) == 0) {
			return faces[i].face;
		}
	}
	FcPattern *pat = FcPatternCreate();
	FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)family);
	FcPatternAddInteger(pat, FC_WEIGHT, weight);
	if (italic) {
		/* Fontconfig makes an oblique of a face with no italic. */
		FcPatternAddInteger(pat, FC_SLANT, FC_SLANT_ITALIC);
	}
	FcPatternAddString(pat, FC_LANG, (const FcChar8 *)"ja");
	FcConfigSubstitute(NULL, pat, FcMatchPattern);
	FcDefaultSubstitute(pat);
	FcResult result;
	FcPattern *match = FcFontMatch(NULL, pat, &result);
	FcPatternDestroy(pat);
	if (!match) {
		return NULL;
	}
	cairo_font_face_t *face = cairo_ft_font_face_create_for_pattern(match);
	FcPatternDestroy(match);
	const int at = next++ % 16;
	if (faces[at].face) {
		glyph_cache_flush(); /* a cached glyph may have come from it */
		cairo_font_face_destroy(faces[at].face);
		free(faces[at].family);
	}
	faces[at].family = strdup(family);
	faces[at].weight = weight;
	faces[at].italic = italic;
	faces[at].face = face;
	return face;
}

/* Outline letters are drawn larger than the bitmap letters' size: an outline
 * face at 12 px has too few pixels for a kanji's strokes and blurs. The
 * system font (menus, titles, buttons) is 13 px, kana and Latin alike; the
 * views font (icon names, lists) 13 px for kana and a pixel less for Latin,
 * so English names still fit an icon's 72 px. Both fit their line boxes
 * (16 and 15 px). */
static double cjk_px(const struct style *st, const struct text_prefs *prefs) {
	return st->fallback_bold ? st->fallback_px * prefs->system_px / 12.0 : st->fallback_px * 13.0 / 11.0;
}

static double glyph_px(const struct style *st, uint32_t cp, bool big, const struct text_prefs *prefs) {
	if (!big) {
		return st->fallback_px;
	}
	if (cjk_cp(cp)) {
		return cjk_px(st, prefs);
	}
	return st->fallback_bold ? st->fallback_px * prefs->system_px / 12.0 : st->fallback_px * 12.0 / 11.0;
}

/* big: an outline letter at cjk_px, in the chosen weight and slant; else a
 * bitmap font's missing European letter, at its old size and look. */
static void fallback_font(cairo_t *cr, const struct style *st, const struct fallback_face *face,
		bool smooth, bool big, const struct text_prefs *prefs, double px) {
	cairo_font_face_t *weighted = big && face && face->family[0] ?
		weighted_face(face->family, st->fallback_bold ? prefs->bold_weight : FC_WEIGHT_REGULAR,
			false) : NULL;
	if (weighted) {
		cairo_set_font_face(cr, weighted);
	} else {
		cairo_select_font_face(cr, face ? face->family : "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL,
			st->fallback_bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
	}
	cairo_set_font_size(cr, px);
	if (big && st->italic && prefs->outline) {
		/* An alias's name: leaned here, as most outline faces (Noto
		 * Sans CJK among them) have no italic of their own. */
		cairo_matrix_t m;
		cairo_matrix_init(&m, px, 0, -0.2 * px, px, 0, 0);
		cairo_set_font_matrix(cr, &m);
	}
	cairo_font_options_t *opts = cairo_font_options_create();
	cairo_font_options_set_antialias(opts, smooth ? CAIRO_ANTIALIAS_GRAY : CAIRO_ANTIALIAS_NONE);
	cairo_font_options_set_hint_style(opts, smooth ? CAIRO_HINT_STYLE_SLIGHT : CAIRO_HINT_STYLE_FULL);
	/* Smoothed: unrounded advances, so a run is spaced evenly as Pango
	 * spaces it, rather than each glyph snapped to a whole pixel. */
	cairo_font_options_set_hint_metrics(opts, smooth ? CAIRO_HINT_METRICS_OFF : CAIRO_HINT_METRICS_ON);
	cairo_set_font_options(cr, opts);
	cairo_font_options_destroy(opts);
}

static struct fallback draw_glyph(uint32_t cp, const struct style *st,
		const struct fallback_face *face, const struct text_prefs *prefs, bool smooth, bool big,
		double frac) {
	char utf8[5] = { 0 };
	if (cp < 0x80) {
		utf8[0] = (char)cp;
	} else if (cp < 0x800) {
		utf8[0] = (char)(0xC0 | (cp >> 6));
		utf8[1] = (char)(0x80 | (cp & 0x3F));
	} else if (cp < 0x10000) {
		utf8[0] = (char)(0xE0 | (cp >> 12));
		utf8[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		utf8[2] = (char)(0x80 | (cp & 0x3F));
	} else {
		utf8[0] = (char)(0xF0 | (cp >> 18));
		utf8[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
		utf8[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
		utf8[3] = (char)(0x80 | (cp & 0x3F));
	}
	const int h = st->font->height;
	const double px = glyph_px(st, cp, big, prefs);
	cairo_surface_t *scratch = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
	cairo_t *cr = cairo_create(scratch);
	fallback_font(cr, st, face, smooth, big, prefs, px);
	cairo_text_extents_t ext;
	cairo_text_extents(cr, utf8, &ext);
	cairo_destroy(cr);
	cairo_surface_destroy(scratch);

	struct fallback fb = { .advance = (int)(ext.x_advance + 0.5), .advance_f = ext.x_advance };
	if (!smooth) {
		frac = 0;
	}
	/* Room for an oblique's lean and a glyph's ink past its advance. */
	fb.width = (int)(frac + ext.x_advance) + 3 + (st->italic ? h / 3 : 0);
	/* The larger letters reach above the bitmap letters' ascent; lowered
	 * by the overshoot (a pixel at most at 1x), as long as the line's
	 * descent has room, they aren't cut at the top of the line box. */
	int drop = 0;
	if (big) {
		/* One drop for the whole line, kana's, so Latin letters beside
		 * them share their baseline. */
		const double line_px = cjk_px(st, prefs);
		const int over = (int)(line_px * 0.88 + 0.999) - st->font->baseline;
		const int room = h - st->font->baseline - (int)(line_px * 0.12 + 0.999);
		/* And a pixel lower (scaled): on the bitmap letters' baseline the
		 * outline letters' middle sat above the line's, and above the
		 * icons beside them. */
		const int nudge = prefs->outline ? (int)(st->fallback_px / 12.0 + 0.5) : 0;
		drop = (over < 0 ? 0 : over) + nudge;
		drop = drop < room ? drop : room;
	}
	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_A8, fb.width, h);
	cr = cairo_create(surf);
	fallback_font(cr, st, face, smooth, big, prefs, px);
	cairo_move_to(cr, frac, st->font->baseline + drop);
	cairo_show_text(cr, utf8);
	cairo_destroy(cr);
	cairo_surface_flush(surf);
	const int stride = cairo_image_surface_get_stride(surf);
	const uint8_t *data = cairo_image_surface_get_data(surf);
	fb.mask = calloc((size_t)fb.width * h, 1);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < fb.width; x++) {
			fb.mask[y * fb.width + x] = smooth ? data[y * stride + x] : data[y * stride + x] >= 128 ? 255 : 0;
		}
	}
	cairo_surface_destroy(surf);
	return fb;
}

/* A glyph's mask, kept for later: a desktop draws the same letters over
 * and over, and every letter is an outline now. The pointer lasts until
 * the next call. The pen's fraction is kept to a quarter pixel. */
static const struct fallback *render_fallback(uint32_t cp, const struct style *st,
		const struct fallback_face *face, const struct text_prefs *prefs, bool smooth, bool big,
		double frac) {
	const int frac4 = smooth ? (int)(frac * 4 + 0.5) % 4 : 0;
	const int px64 = (int)(glyph_px(st, cp, big, prefs) * 64 + 0.5);
	const int flags = (smooth ? 1 : 0) | (big ? 2 : 0) | (st->fallback_bold ? 4 : 0) |
		(st->italic ? 8 : 0) | (prefs->outline ? 16 : 0);
	const int weight = prefs->bold_weight;
	uint32_t hash = cp * 2654435761u ^ (uint32_t)px64 * 40503u ^ (uint32_t)(uintptr_t)face ^
		(uint32_t)(frac4 * 7 + flags * 131 + st->font->height * 31 + weight);
	struct cached_glyph *slot = &glyph_cache[hash % GLYPH_CACHE];
	if (slot->used && slot->cp == cp && slot->face == face && slot->px64 == px64 &&
			slot->h == st->font->height && slot->baseline == st->font->baseline &&
			slot->frac4 == frac4 && slot->flags == (flags | weight << 8)) {
		return &slot->fb;
	}
	if (slot->used) {
		free(slot->fb.mask);
	}
	*slot = (struct cached_glyph){
		.used = true, .cp = cp, .face = face, .px64 = px64, .h = st->font->height,
		.baseline = st->font->baseline, .frac4 = frac4, .flags = flags | weight << 8,
		.fb = draw_glyph(cp, st, face, prefs, smooth, big, frac4 / 4.0),
	};
	return &slot->fb;
}

/* ---- rendering ------------------------------------------------------------ */

/* Whole pixels for the pen (positive values only, as pens are). */
static double pen_floor(double v) {
	return (double)(long)v;
}
static double pen_ceil(double v) {
	const double f = pen_floor(v);
	return v - f > 1e-6 ? f + 1 : f;
}

static struct plat_text *render_exact(const char *utf8, const struct style *st) {
	const struct pl_bitmap_font *f = st->font;

	/* Arabic joins and reads right-to-left; the bitmap path below draws one
	 * isolated glyph per codepoint, so hand the whole line to the shaper. */
	if (pl_has_arabic(utf8)) {
		struct plat_text *shaped = pl_shape_arabic(utf8, f->height, f->baseline,
			(int)(st->fallback_px + 0.5), st->fallback_bold);
		if (shaped) {
			return shaped;
		}
	}

	const struct text_prefs prefs = text_prefs();
	/* Measure: the pen starts at column 1, as callers expect. Smoothed
	 * outline letters advance by fractions of a pixel; a bitmap letter after
	 * them starts on the next whole pixel. */
	double pen_f = 0;
	for (const char *s = utf8; *s;) {
		uint32_t cp = next_cp(&s);
		const struct pl_glyph *g = prefs.outline ? NULL : find_glyph(f, cp);
		if (g) {
			pen_f = pen_ceil(pen_f) + g->advance;
			continue;
		}
		const bool big = prefs.outline || cjk_cp(cp);
		const bool smooth = big && prefs.smooth;
		const struct fallback_face *face = fallback_face_for(cp, st->fallback_bold, &prefs);
		const struct fallback *fb = render_fallback(cp, st, face, &prefs, smooth, big,
			pen_f - pen_floor(pen_f));
		pen_f = smooth ? pen_f + fb->advance_f : pen_ceil(pen_f) + fb->advance;
	}
	const int advance = (int)pen_ceil(pen_f);
	const int slant = st->italic ? (f->baseline + 1) / 2 : 0;
	struct plat_text *text = calloc(1, sizeof(*text));
	text->width = 1 + advance + slant + 4;
	text->height = f->height;
	text->baseline = f->baseline;
	text->advance = advance;
	text->stride = text->width;
	text->mask = calloc((size_t)text->stride * text->height, 1);
	text->utf8 = strdup(utf8);

	pen_f = 1;
	int first_pen = -1; /* where the first letter (not a space) is set */
	for (const char *s = utf8; *s;) {
		uint32_t cp = next_cp(&s);
		const struct pl_glyph *g = prefs.outline ? NULL : find_glyph(f, cp);
		const bool big = !g && (prefs.outline || cjk_cp(cp));
		const bool smooth = big && prefs.smooth;
		if (!smooth) {
			pen_f = pen_ceil(pen_f);
		}
		const int pen = (int)pen_floor(pen_f);
		if (first_pen < 0 && cp != ' ') {
			first_pen = pen;
		}
		if (g) {
			for (int r = 0; r < g->rows; r++) {
				const int y = g->top + r;
				const int row = f->baseline + y;
				const int dx = st->italic ? italic_shift(y, st->quarters) : 0;
				const uint32_t bits = f->rows[g->first + r];
				for (int x = 0; x < 32; x++) {
					const int col = pen + x + dx;
					if ((bits >> x) & 1 && col >= 0 && col < text->width) {
						text->mask[row * text->stride + col] = 255;
					}
				}
			}
			pen_f += g->advance;
			continue;
		}
		const struct fallback_face *face = fallback_face_for(cp, st->fallback_bold, &prefs);
		const struct fallback *fb = render_fallback(cp, st, face, &prefs, smooth, big, pen_f - pen);
		for (int y = 0; y < f->height; y++) {
			for (int x = 0; x < fb->width && pen + x < text->width; x++) {
				uint8_t *m = &text->mask[y * text->stride + pen + x];
				if (fb->mask[y * fb->width + x] > *m) {
					*m = fb->mask[y * fb->width + x]; /* coverage, 255 when not smoothed */
				}
			}
		}
		pen_f += smooth ? fb->advance_f : fb->advance;
	}

	/* Where the ink is, for aligning and centring. Smoothed letters have
	 * faint edge pixels a round letter's shows a column early, so left-
	 * aligned lines (a menu's items) wandered by a pixel or two: only
	 * pixels at least 40% covered count, unless a text has none. */
	const uint8_t at_least = prefs.outline && prefs.smooth ? 100 : 1;
	for (int pass = 0; pass < 2; pass++) {
		const uint8_t threshold = pass ? 1 : at_least;
		text->ink_l = text->ink_r = -1;
		for (int x = 0; x < text->width; x++) {
			for (int y = 0; y < text->height; y++) {
				if (text->mask[y * text->stride + x] >= threshold) {
					if (text->ink_l < 0) {
						text->ink_l = x;
					}
					text->ink_r = x;
					break;
				}
			}
		}
		if (text->ink_l >= 0 || threshold == 1) {
			break;
		}
	}
	/* Outline text lines up on where its first letter is set, not on that
	 * letter's ink: a kanji or kana sits in its square with some room on
	 * the left (キ, 一, 数 more than ア), so lines aligned on ink looked a
	 * pixel apart. Japanese is set on the squares, as Mac OS did. */
	if (prefs.outline && first_pen >= 0 && text->ink_l > first_pen) {
		text->ink_l = first_pen;
	}
	return text;
}

static int ink_width(const struct plat_text *t) {
	return t->ink_l < 0 ? 0 : t->ink_r - t->ink_l + 1;
}

static struct plat_text *render(const char *utf8, int max_ink_width, enum pl_font font);

struct plat_text *text_render_font(const char *utf8, int max_ink_width, enum pl_font font) {
	struct plat_text *text = render(utf8, max_ink_width, font);
	if (text) {
		text->font = font;
	}
	return text;
}

/* A stacked text's lines, each redrawn in `st`, stacked as items.cpp stacks
 * them at 1x: one line's height apart, each centred or from the left, ink
 * from column 0. */
static struct plat_text *render_stacked(const struct plat_text *text, const struct style *st) {
	char *copy = strdup(text->utf8);
	struct plat_text *lines[16];
	int n = 0, width = 0, pitch = 0;
	for (char *save = NULL, *line = strtok_r(copy, "\n", &save); line && n < 16;
			line = strtok_r(NULL, "\n", &save)) {
		struct plat_text *l = render_exact(line, st);
		if (!l) {
			continue;
		}
		lines[n++] = l;
		if (l->ink_l >= 0 && l->ink_r - l->ink_l + 1 > width) {
			width = l->ink_r - l->ink_l + 1;
		}
		if (l->height > pitch) {
			pitch = l->height;
		}
	}
	free(copy);
	if (!n || !width) {
		for (int i = 0; i < n; i++) {
			text_destroy(lines[i]);
		}
		return NULL;
	}
	struct plat_text *t = calloc(1, sizeof(*t));
	t->width = t->stride = t->advance = width;
	t->height = pitch * n;
	t->baseline = lines[0]->baseline;
	t->mask = calloc((size_t)t->stride * t->height, 1);
	for (int i = 0; i < n; i++) {
		const struct plat_text *l = lines[i];
		if (l->ink_l >= 0) {
			const int inkw = l->ink_r - l->ink_l + 1;
			const int x0 = (text->stacked == 2 ? (width - inkw) / 2 : 0) - l->ink_l;
			for (int y = 0; y < l->height; y++) {
				for (int x = l->ink_l; x <= l->ink_r; x++) {
					t->mask[(pitch * i + y) * t->stride + x0 + x] = l->mask[y * l->stride + x];
				}
			}
		}
		text_destroy(lines[i]);
	}
	t->ink_l = 0;
	t->ink_r = width - 1;
	t->utf8 = strdup(text->utf8);
	t->font = text->font;
	t->stacked = text->stacked;
	return t;
}

struct plat_text *text_render_scaled(const struct plat_text *text, int quarters) {
	if (!text || !text->utf8 || quarters < 5 || text->font < 0 || text->font > 2 ||
			quarters > (outline_text() ? MAX_QUARTERS : 7)) {
		return NULL;
	}
	struct style st;
	style_for(text->font, quarters, &st);
	if (text->stacked) {
		struct plat_text *scaled = render_stacked(text, &st);
		if (scaled) {
			scaled->font = text->font;
		}
		return scaled;
	}
	struct plat_text *scaled = render_exact(text->utf8, &st);
	if (scaled) {
		scaled->font = text->font;
	}
	return scaled;
}

/* Whether the active theme bundle has a file. */
static bool theme_asset(const char *relative) {
	char path[4096];
	return zac_theme_asset(relative, path, sizeof(path));
}

/* The active theme's own system and views fonts (its fonts folder's .pfont files)
 * replace ZacOS's at 1x, loaded once per program; a missing or malformed file
 * keeps ZacOS's font. The rasterized faces (theme-system/views) are the
 * theme's own and win at draw time; the old Mac OS 9 bitmap strikes
 * (system.pfont/views.pfont) are only the fallback when a bundle has no
 * rasterized face. A strike can be damaged (the 9-point views strikes lost
 * their left strokes), so it must not shadow a rasterized face that the
 * drawer is about to use anyway. The scaled fonts stay ZacOS's. */
static void theme_fonts_once(void) {
	static bool done = false;
	if (done) {
		return;
	}
	done = true;
	char path[4096];
	if (!theme_asset("fonts/theme-system-12.pfont") &&
			zac_theme_asset("fonts/system.pfont", path, sizeof(path))) {
		struct pl_bitmap_font *f = pfont_load(path);
		if (f) {
			styles[PL_FONT_SYSTEM].font = f;
		}
	}
	if (!theme_asset("fonts/theme-views-11.pfont") &&
			zac_theme_asset("fonts/views.pfont", path, sizeof(path))) {
		struct pl_bitmap_font *f = pfont_load(path);
		if (f) {
			styles[PL_FONT_VIEWS].font = f;
			styles[PL_FONT_VIEWS_ITALIC].font = f;
		}
	}
}

/* The pseudo-locale check (docs/i18n.md) sets this: a string that had to be
 * cut is a translation that no longer fits, and this names the string to fix. */
static bool text_strict(void) {
	const char *v = getenv("ZACOS9_TEXT_STRICT");
	return v && *v && strcmp(v, "0") != 0;
}

static struct plat_text *render(const char *utf8, int max_ink_width, enum pl_font font) {
	theme_fonts_once();
	struct style storage;
	style_for(font, 0, &storage);
	const struct style *st = &storage;
	struct plat_text *text = render_exact(utf8, st);
	if (ink_width(text) <= max_ink_width) {
		return text;
	}
	if (text_strict()) {
		fprintf(stderr, "zacos9: text truncated to %d px: \"%s\"\n", max_ink_width, utf8);
	}
	text_destroy(text);

	/* Drop trailing characters (whole UTF-8 sequences) until it fits. */
	size_t len = strlen(utf8);
	char *buf = malloc(len + sizeof("…"));
	text = NULL;
	while (len > 0) {
		do {
			len--;
		} while (len > 0 && ((unsigned char)utf8[len] & 0xC0) == 0x80);
		memcpy(buf, utf8, len);
		strcpy(buf + len, "…");
		text = render_exact(buf, st);
		if (ink_width(text) <= max_ink_width) {
			break;
		}
		text_destroy(text);
		text = NULL;
	}
	if (!text) {
		text = render_exact("", st);
	}
	free(buf);
	return text;
}

struct plat_text *text_render(const char *utf8, int max_ink_width) {
	return text_render_font(utf8, max_ink_width, PL_FONT_SYSTEM);
}

void text_destroy(struct plat_text *text) {
	if (text) {
		free(text->utf8);
		free(text->mask);
		free(text);
	}
}
