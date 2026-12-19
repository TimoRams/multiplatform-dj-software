#pragma once

#include <QPainter>

namespace waveform_render {

// The number is the pad slot, independent of the cue name or timeline order.
inline void drawCueNumber(QPainter& painter, const QRectF& rect, QColor color, int number)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    color.setAlpha(255);
    painter.setBrush(color);
    painter.setPen(QPen(QColor(0, 0, 0, 180), 1.0));
    painter.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
    const int brightness = (color.red() * 299 + color.green() * 587 + color.blue() * 114) / 1000;
    painter.setPen(brightness < 140 ? Qt::white : Qt::black);
    QFont font = painter.font();
    font.setPixelSize(rect.height() >= 16 ? 11 : 10);
    font.setWeight(QFont::Bold);
    painter.setFont(font);
    painter.drawText(rect, Qt::AlignCenter, QString::number(number));
    painter.restore();
}

} // namespace waveform_render
