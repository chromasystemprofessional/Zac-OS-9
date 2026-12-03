#pragma once

/*
 * Bridge between our pixel painters (lib/) and Qt: draw at 1x into a
 * QImage, then let Qt scale it to the output with nearest-neighbour so the
 * 1990s pixel art stays exact at 2x/3x; at 1.25x, 1.5x and 1.75x it is
 * scaled here instead (blitPixels).
 */

#include <QImage>
#include <QPainter>
#include <QStringList>
#include <QTextBoundaryFinder>
#include <QVector>
#include <QWidget>
#include <utility>

#include "draw.h"
#include "i18n.h"
#include "icons.h"
#include "text.h"

/* A 1x image drawn with its top left at `at`. At a whole-number scale Qt
 * enlarges it exactly. At 1.25, 1.5 and 1.75 it is made here at the
 * window's own pixels, from where it is in the window (lib/draw.c pl_snap;
 * zacos9-wm starts a window where the screen's pixel pattern does), and
 * drawn one for one: each 1x pixel one or two whole pixels, the same
 * pattern across every image in the window and its frame, as zacos9-wm
 * and the menu bar draw theirs. (Qt's own enlarging rounds from each
 * image's place, so neighbours' patterns would differ.) */
inline void blitPixels(QPainter &p, const QImage &img, QPoint at, const pl_canvas *canvas = nullptr) {
	p.setRenderHint(QPainter::SmoothPixmapTransform, false);
	const qreal dpr = p.device() ? p.device()->devicePixelRatioF() : 1;
	const int quarters = qRound(dpr * 4);
	const QTransform &t = p.transform();
	QPointF where = t.map(QPointF(at));
	if (auto *widget = dynamic_cast<QWidget *>(p.device())) {
		where += widget->mapTo(widget->window(), QPoint());
	}
	const int ux = qRound(where.x()), uy = qRound(where.y());
	if (!pl_redraw_quarters(quarters) || qAbs(dpr * 4 - quarters) > 0.01 || t.type() > QTransform::TxTranslate ||
			qAbs(where.x() - ux) > 0.001 || qAbs(where.y() - uy) > 0.001 ||
			img.format() != QImage::Format_ARGB32_Premultiplied) {
		p.drawImage(QRect(at, img.size()), img);
		return;
	}
	const int dx = pl_snap(ux, quarters), dy = pl_snap(uy, quarters);
	QImage big(pl_snap(ux + img.width(), quarters) - dx, pl_snap(uy + img.height(), quarters) - dy,
		QImage::Format_ARGB32_Premultiplied);
	if (big.isNull() || img.bytesPerLine() != img.width() * 4 || big.bytesPerLine() != big.width() * 4) {
		p.drawImage(QRect(at, img.size()), img);
		return;
	}
	if (canvas && canvas->px == reinterpret_cast<const uint32_t *>(img.constBits()) &&
			canvas->width == img.width() && canvas->height == img.height()) {
		/* Its text in the font for this scale (lib/text.c). */
		pl_snap_scale_canvas(canvas, ux, uy, quarters, reinterpret_cast<uint32_t *>(big.bits()));
	} else {
		pl_snap_scale(reinterpret_cast<const uint32_t *>(img.constBits()), img.width(), img.height(), ux,
			uy, quarters, reinterpret_cast<uint32_t *>(big.bits()));
	}
	big.setDevicePixelRatio(dpr);
	/* At the window's pixel (dx, dy): that, logical, less what `at` adds. */
	p.drawImage(QPointF(at) + QPointF(dx / dpr - ux, dy / dpr - uy), big);
}

/* A 1x image to draw on with lib/, its text logged so that at 1.25x, 1.5x
 * and 1.75x blit draws it again in the font for that scale. */
struct Pixels {
	QImage img;
	pl_canvas c;

	Pixels(int w, int h)
		: img(w > 0 ? w : 1, h > 0 ? h : 1, QImage::Format_ARGB32_Premultiplied) {
		img.fill(0);
		uint32_t *px = reinterpret_cast<uint32_t *>(img.bits());
		const int stride = static_cast<int>(img.bytesPerLine() / 4);
		c = { px, stride, 0, 0, img.width(), img.height(), pl_text_log_new(px, stride),
			false, PL_PUT_RAW };
	}
	~Pixels() { pl_text_log_free(c.log); }
	Pixels(const Pixels &) = delete;
	Pixels &operator=(const Pixels &) = delete;
	Pixels(Pixels &&o) noexcept : img(std::move(o.img)), c(o.c) { o.c.log = nullptr; }

	void blit(QPainter &p, int x = 0, int y = 0) const {
		blitPixels(p, img, QPoint(x, y), &c);
	}
};

/* Owning wrapper for a rendered text mask. */
struct Text {
	plat_text *t = nullptr;
	Text() = default;
	Text(const QString &s, int max_width, pl_font font) {
		t = text_render_font(zacos9_label(s.toUtf8().constData()), max_width, font);
	}
	Text(const Text &) = delete;
	Text &operator=(const Text &) = delete;
	Text(Text &&o) noexcept : t(o.t) { o.t = nullptr; }
	Text &operator=(Text &&o) noexcept {
		std::swap(t, o.t);
		return *this;
	}
	~Text() { text_destroy(t); }
	int inkWidth() const { return t && t->ink_l >= 0 ? t->ink_r - t->ink_l + 1 : 0; }
};

/* Greedy wrap at Unicode line-break opportunities. Spaces are the only
 * breaks in English, but Japanese has none: without this a paragraph is
 * one unbreakable word. A run wider than the line (a long URL, say) is cut
 * between characters rather than allowed to overflow. */
inline QStringList wrapText(const QString &in, int width, pl_font font) {
	/* Translated whole, before it is cut into lines (zacos9_label). */
	const QString s = QString::fromUtf8(zacos9_label(in.toUtf8().constData()));
	/* A newline is a hard break, never a break opportunity to wrap across:
	 * the bitmap fonts have no glyph for it, so one left inside a line
	 * would draw as a missing-glyph box. A blank line stays as an empty
	 * row, which is how paragraphs are told apart. Leading and trailing
	 * blank lines are not rows. */
	const QString text = s.trimmed();
	if (text.contains('\n')) {
		QStringList lines;
		for (const QString &paragraph : text.split('\n')) {
			if (paragraph.trimmed().isEmpty()) {
				if (!lines.isEmpty() && !lines.last().isEmpty()) {
					lines << QString();
				}
			} else {
				lines += wrapText(paragraph, width, font);
			}
		}
		return lines;
	}
	QStringList lines;
	if (s.isEmpty()) {
		return lines;
	}
	const int n = s.size();
	QTextBoundaryFinder finder(QTextBoundaryFinder::Line, s);
	QVector<int> breaks;
	breaks.append(0);
	for (int p = finder.toNextBoundary(); p >= 0; p = finder.toNextBoundary()) {
		if (p > 0 && p <= n) {
			breaks.append(p);
		}
		if (p == n) {
			break;
		}
	}
	if (breaks.last() != n) {
		breaks.append(n);
	}
	const auto fits = [&](int from, int to) {
		return Text(s.mid(from, to - from).trimmed(), 100000, font).inkWidth() <= width;
	};
	int start = 0;
	while (start < n) {
		while (start < n && s.at(start).isSpace()) {
			++start;
		}
		if (start >= n) {
			break;
		}
		int best = -1;
		for (int p : breaks) {
			if (p <= start) {
				continue;
			}
			if (!fits(start, p)) {
				break;
			}
			best = p;
		}
		if (best < 0) {
			int p = start;
			while (p < n) {
				int next = p + 1;
				if (next < n && s.at(p).isHighSurrogate() && s.at(next).isLowSurrogate()) {
					++next;
				}
				if (!fits(start, next)) {
					break;
				}
				p = next;
			}
			best = p > start ? p : qMin(start + 1, n);
		}
		const QString line = s.mid(start, best - start).trimmed();
		if (!line.isEmpty()) {
			lines << line;
		}
		start = best;
	}
	return lines;
}
