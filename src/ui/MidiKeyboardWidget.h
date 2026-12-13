// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QHash>
#include <QSet>
#include <QVector>
#include <QWidget>

class MidiKeyboardWidget final : public QWidget {
    Q_OBJECT

public:
    explicit MidiKeyboardWidget(QWidget* parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    void allNotesOff();

signals:
    void noteOn(int note, int velocity);
    void noteOff(int note);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    struct Key {
        int note = 0;
        QRectF rect;
        bool black = false;
    };

    void rebuildGeometry();
    int noteAt(const QPointF& position) const;
    void pressNote(int note, int velocity);
    void releaseNote(int note);

    int m_lowestNote = 48;
    int m_octaves = 3;
    QVector<Key> m_keys;
    QSet<int> m_activeNotes;
    QHash<int, int> m_computerNotes;
    int m_mouseNote = -1;
};