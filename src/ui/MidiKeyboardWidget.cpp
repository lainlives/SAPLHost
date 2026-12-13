// SPDX-License-Identifier: GPL-3.0-only

#include "MidiKeyboardWidget.h"

#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>

#include <algorithm>

namespace {

bool isBlackKey(int note)
{
    switch (note % 12) {
    case 1:
    case 3:
    case 6:
    case 8:
    case 10:
        return true;
    default:
        return false;
    }
}

constexpr int kVelocity = 100;

} // namespace

MidiKeyboardWidget::MidiKeyboardWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("MidiKeyboard"));
    setFocusPolicy(Qt::StrongFocus);
    setMinimumHeight(96);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

QSize MidiKeyboardWidget::sizeHint() const
{
    return QSize(900, 120);
}

QSize MidiKeyboardWidget::minimumSizeHint() const
{
    return QSize(480, 96);
}

void MidiKeyboardWidget::allNotesOff()
{
    const QList<int> notes = m_activeNotes.values();
    for (int note : notes) {
        releaseNote(note);
    }
    m_mouseNote = -1;
    m_computerNotes.clear();
}

void MidiKeyboardWidget::rebuildGeometry()
{
    m_keys.clear();

    const int whiteCount = 7 * m_octaves + 1;
    const qreal whiteWidth = static_cast<qreal>(width()) / static_cast<qreal>(whiteCount);
    const qreal whiteHeight = height();
    const qreal blackWidth = whiteWidth * 0.62;
    const qreal blackHeight = whiteHeight * 0.62;

    int whiteIndex = 0;
    for (int offset = 0; offset <= 12 * m_octaves; ++offset) {
        const int note = m_lowestNote + offset;
        if (isBlackKey(note)) {
            const qreal center = static_cast<qreal>(whiteIndex) * whiteWidth;
            Key key;
            key.note = note;
            key.black = true;
            key.rect = QRectF(center - blackWidth / 2.0, 0.0, blackWidth, blackHeight);
            m_keys.append(key);
        } else {
            Key key;
            key.note = note;
            key.black = false;
            key.rect = QRectF(static_cast<qreal>(whiteIndex) * whiteWidth, 0.0,
                              whiteWidth + 0.5, whiteHeight);
            m_keys.append(key);
            ++whiteIndex;
        }
    }
}

int MidiKeyboardWidget::noteAt(const QPointF& position) const
{
    for (auto it = m_keys.crbegin(); it != m_keys.crend(); ++it) {
        if (it->black && it->rect.contains(position)) {
            return it->note;
        }
    }
    for (const Key& key : m_keys) {
        if (!key.black && key.rect.contains(position)) {
            return key.note;
        }
    }
    return -1;
}

void MidiKeyboardWidget::pressNote(int note, int velocity)
{
    if (note < 0 || note > 127 || m_activeNotes.contains(note)) {
        return;
    }
    m_activeNotes.insert(note);
    update();
    emit noteOn(note, std::clamp(velocity, 1, 127));
}

void MidiKeyboardWidget::releaseNote(int note)
{
    if (!m_activeNotes.remove(note)) {
        return;
    }
    update();
    emit noteOff(note);
}

void MidiKeyboardWidget::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(rect(), palette().color(QPalette::Window));

    const QColor whiteColor = palette().color(QPalette::Base);
    const QColor blackColor = palette().color(QPalette::Text);
    const QColor pressedColor = palette().color(QPalette::Highlight);
    const QColor borderColor = palette().color(QPalette::Mid);

    for (const Key& key : m_keys) {
        if (key.black) {
            continue;
        }
        painter.fillRect(key.rect, m_activeNotes.contains(key.note) ? pressedColor : whiteColor);
        painter.setPen(borderColor);
        painter.drawRect(key.rect.adjusted(0, 0, -1, -1));
    }

    for (const Key& key : m_keys) {
        if (!key.black) {
            continue;
        }
        painter.fillRect(key.rect, m_activeNotes.contains(key.note) ? pressedColor : blackColor);
        painter.setPen(borderColor);
        painter.drawRect(key.rect.adjusted(0, 0, -1, -1));
    }

    QFont labelFont = font();
    labelFont.setPointSizeF(std::max(7.0, labelFont.pointSizeF() - 2.0));
    painter.setFont(labelFont);
    painter.setPen(palette().color(QPalette::Text));
    for (const Key& key : m_keys) {
        if (key.black || key.note % 12 != 0) {
            continue;
        }
        const int octave = key.note / 12 - 1;
        const QString label = QStringLiteral("C%1").arg(octave);
        painter.drawText(key.rect.adjusted(4, 0, -4, -4),
                         Qt::AlignLeft | Qt::AlignBottom, label);
    }
}

void MidiKeyboardWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    rebuildGeometry();
}

void MidiKeyboardWidget::mousePressEvent(QMouseEvent* event)
{
    setFocus(Qt::MouseFocusReason);
    if (event->button() != Qt::LeftButton) {
        return;
    }
    m_mouseNote = noteAt(event->position());
    if (m_mouseNote >= 0) {
        pressNote(m_mouseNote, kVelocity);
    }
}

void MidiKeyboardWidget::mouseMoveEvent(QMouseEvent* event)
{
    if ((event->buttons() & Qt::LeftButton) == 0) {
        return;
    }
    const int note = noteAt(event->position());
    if (note == m_mouseNote) {
        return;
    }
    if (m_mouseNote >= 0) {
        releaseNote(m_mouseNote);
    }
    m_mouseNote = note;
    if (m_mouseNote >= 0) {
        pressNote(m_mouseNote, kVelocity);
    }
}

void MidiKeyboardWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        return;
    }
    if (m_mouseNote >= 0) {
        releaseNote(m_mouseNote);
        m_mouseNote = -1;
    }
}

void MidiKeyboardWidget::keyPressEvent(QKeyEvent* event)
{
    if (event->isAutoRepeat()) {
        return;
    }

    static const QHash<int, int> keyToSemitone = {
        {Qt::Key_Z, 0},  {Qt::Key_S, 1},  {Qt::Key_X, 2},  {Qt::Key_D, 3},
        {Qt::Key_C, 4},  {Qt::Key_V, 5},  {Qt::Key_G, 6},  {Qt::Key_B, 7},
        {Qt::Key_H, 8},  {Qt::Key_N, 9},  {Qt::Key_J, 10}, {Qt::Key_M, 11},
        {Qt::Key_Q, 12}, {Qt::Key_2, 13}, {Qt::Key_W, 14}, {Qt::Key_3, 15},
        {Qt::Key_E, 16}, {Qt::Key_R, 17}, {Qt::Key_5, 18}, {Qt::Key_T, 19},
        {Qt::Key_6, 20}, {Qt::Key_Y, 21}, {Qt::Key_7, 22}, {Qt::Key_U, 23},
    };

    const auto found = keyToSemitone.constFind(event->key());
    if (found == keyToSemitone.cend()) {
        QWidget::keyPressEvent(event);
        return;
    }

    const int note = m_lowestNote + found.value();
    if (note < 0 || note > 127 || m_computerNotes.contains(event->key())) {
        return;
    }
    m_computerNotes.insert(event->key(), note);
    pressNote(note, kVelocity);
}

void MidiKeyboardWidget::keyReleaseEvent(QKeyEvent* event)
{
    if (event->isAutoRepeat()) {
        return;
    }
    const auto it = m_computerNotes.find(event->key());
    if (it == m_computerNotes.end()) {
        QWidget::keyReleaseEvent(event);
        return;
    }
    const int note = it.value();
    m_computerNotes.erase(it);
    releaseNote(note);
}

void MidiKeyboardWidget::focusOutEvent(QFocusEvent* event)
{
    allNotesOff();
    QWidget::focusOutEvent(event);
}