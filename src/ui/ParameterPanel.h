// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QWidget>

#include <vector>

class QLabel;
class QScrollArea;
class QSlider;
class QTimer;
class QVBoxLayout;
class IPluginInstance;

class ParameterPanel final : public QWidget {
    Q_OBJECT

public:
    explicit ParameterPanel(QWidget* parent = nullptr);

    void setInstance(IPluginInstance* instance);

private:
    void rebuild();
    void refresh();

    struct Row {
        QLabel* name = nullptr;
        QLabel* value = nullptr;
        QSlider* slider = nullptr;
    };

    IPluginInstance* m_instance = nullptr;
    QScrollArea* m_scroll = nullptr;
    QWidget* m_content = nullptr;
    QVBoxLayout* m_contentLayout = nullptr;
    std::vector<Row> m_rows;
    QTimer* m_timer = nullptr;
    bool m_updating = false;
};
