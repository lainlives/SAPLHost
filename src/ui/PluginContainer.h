// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QWidget>

class PluginContainer final : public QWidget {
public:
    explicit PluginContainer(QWidget* parent = nullptr);

    WId nativeHandle() const;
    void setPreferredSize(int width, int height);
};