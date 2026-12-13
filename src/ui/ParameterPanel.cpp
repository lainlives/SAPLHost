// SPDX-License-Identifier: GPL-3.0-only

#include "ParameterPanel.h"

#include "plugin/PluginInstance.h"

#include <QGridLayout>
#include <QLabel>
#include <QLayoutItem>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

ParameterPanel::ParameterPanel(QWidget* parent)
    : QWidget(parent)
    , m_scroll(new QScrollArea(this))
    , m_content(new QWidget)
    , m_contentLayout(new QVBoxLayout(m_content))
    , m_timer(new QTimer(this))
{
    m_contentLayout->setContentsMargins(8, 8, 8, 8);
    m_contentLayout->setSpacing(6);
    m_scroll->setWidgetResizable(true);
    m_scroll->setWidget(m_content);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_scroll);

    m_timer->setInterval(100);
    connect(m_timer, &QTimer::timeout, this, &ParameterPanel::refresh);
    m_timer->start();
}

void ParameterPanel::setInstance(IPluginInstance* instance)
{
    m_instance = instance;
    if (instance != nullptr) {
        m_timer->start();
    } else {
        m_timer->stop();
    }
    rebuild();
}

void ParameterPanel::rebuild()
{
    m_updating = true;
    m_rows.clear();

    while (QLayoutItem* item = m_contentLayout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->deleteLater();
        }
        delete item;
    }

    if (m_instance != nullptr) {
        auto* grid = new QGridLayout;
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(4);
        grid->setColumnStretch(1, 1);

        const std::size_t count = m_instance->parameterCount();
        for (std::size_t index = 0; index < count; ++index) {
            const int row = static_cast<int>(index);

            const PluginParameterInfo info = m_instance->parameterInfo(index);
            auto* name = new QLabel(info.name, m_content);
            name->setMinimumWidth(120);
            auto* slider = new QSlider(Qt::Horizontal, m_content);
            slider->setRange(0, 1000);
            slider->setValue(
                static_cast<int>(m_instance->parameterValue(index) * 1000.0 + 0.5));
            auto* value = new QLabel(m_content);
            value->setMinimumWidth(90);
            value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

            connect(slider, &QSlider::valueChanged, this, [this, index](int position) {
                if (m_updating || m_instance == nullptr) {
                    return;
                }
                m_instance->setParameter(index, static_cast<double>(position) / 1000.0);
            });

            grid->addWidget(name, row, 0);
            grid->addWidget(slider, row, 1);
            grid->addWidget(value, row, 2);
            m_rows.push_back(Row{name, value, slider});
        }

        m_contentLayout->addLayout(grid);
        m_contentLayout->addStretch(1);
    }

    m_updating = false;
    refresh();
}

void ParameterPanel::refresh()
{
    if (m_instance == nullptr || m_updating || !isVisible()) {
        return;
    }

    m_updating = true;
    for (std::size_t index = 0; index < m_rows.size(); ++index) {
        Row& row = m_rows[index];
        if (row.slider == nullptr || row.slider->isSliderDown()) {
            continue;
        }
        const int position = static_cast<int>(m_instance->parameterValue(index) * 1000.0 + 0.5);
        const QSignalBlocker blocker(row.slider);
        row.slider->setValue(position);
        row.value->setText(m_instance->parameterText(index));
    }
    m_updating = false;
}
