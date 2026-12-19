#pragma once

#include <QDragEnterEvent>
#include <type_traits>

// Older Qt 6 versions only provide the integer-position constructor.
inline auto dragEnterPosition(QPointF position)
{
    if constexpr (std::is_constructible_v<QDragEnterEvent, QPointF, Qt::DropActions,
                                          const QMimeData*, Qt::MouseButtons, Qt::KeyboardModifiers>)
        return position;
    else
        return position.toPoint();
}
