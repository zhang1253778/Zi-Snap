#pragma once

class QPainter;
class QPixmap;
class QWidget;
struct CapturePreferences;

#include <QImage>
#include <QList>
#include <QRectF>

void showPinnedImage(QImage image, QRectF screenRegion);
QList<QWidget*> visiblePinnedImages();
void showImageEditor(QImage image = {});
void showLongCaptureReview(QImage image);
void paintPinnedImage(QPainter& painter, QRectF bounds, const QPixmap& image, const CapturePreferences& preferences);
