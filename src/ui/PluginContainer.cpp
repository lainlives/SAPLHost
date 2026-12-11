// SPDX-License-Identifier: GPL-3.0-only

#include "PluginContainer.h"

#include <QSizePolicy>
#include <algorithm>

PluginContainer::PluginContainer(QWidget* parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAutoFillBackground(false);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

WId PluginContainer::nativeHandle() const
{
    return winId();
}

void PluginContainer::setPreferredSize(int width, int height)
{
    setFixedSize(std::max(1, width), std::max(1, height));
}
