#pragma once

#include "imaging/document_merge.h"

#include <QFutureWatcher>
#include <QWidget>

class QLabel;
class QPushButton;
class QComboBox;
class QSpinBox;
class QStackedWidget;
class ReorderableImageList;
class SettingsColorButton;

class DocumentMergeWorkspace final : public QWidget
{
    Q_OBJECT

public:
    explicit DocumentMergeWorkspace(QWidget* parent = nullptr);
    bool hasPages() const { return !document_.pages().isEmpty(); }
    void save();

signals:
    void closeRequested();

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void importFiles(const QStringList& paths);
    void removeSelection();
    void refresh();
    void updatePreviews();
    void updateActions();
    DocumentMerge::Options options() const;
    bool busy() const { return attempted_ != 0 || exporting_; }

    DocumentMerge document_;
    QStackedWidget* views_;
    ReorderableImageList* pages_;
    QPushButton* add_;
    QPushButton* remove_;
    QPushButton* save_;
    QLabel* count_;
    QLabel* status_;
    QComboBox* format_;
    QSpinBox* width_;
    QSpinBox* height_;
    QSpinBox* margin_;
    QSpinBox* quality_;
    SettingsColorButton* background_;
    qsizetype attempted_ = 0;
    bool exporting_ = false;
    QFutureWatcher<QList<ImageIO::FileImage>> importer_;
    QFutureWatcher<QString> exporter_;
};
