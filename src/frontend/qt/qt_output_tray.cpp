// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/qt/qt_output_tray.hpp"

#include "app/application.hpp"
#include "app/printer_look.hpp"
#include "tray/paper.hpp"
#include "frontend/qt/qt_printer_fonts.hpp"
#include "frontend/qt/qt_util.hpp"
#include "tray/output_tray.hpp"
#include "tray/tray_render.hpp"
#include "tray/tray_view.hpp"
#include "util/strings.hpp"

#include <QAbstractItemView>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QKeySequence>
#include <QLabel>
#include <QPageLayout>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPrintDialog>
#include <QPrinter>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSplitter>
#include <QStyle>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>

namespace em34xx::qt {

namespace {

QImage rgb_qimage(const RgbImage& rgb) {
    QImage img(rgb.width, rgb.height, QImage::Format_RGB888);
    for (int y = 0; y < rgb.height; ++y)
        std::copy_n(rgb.rgb.data() + size_t(y) * size_t(rgb.width) * 3, size_t(rgb.width) * 3, img.scanLine(y));
    return img;
}

QImage page_image(const pcl::Page& page) {
    // Format_Grayscale8 rows are 32-bit aligned: copy row by row.
    QImage img(page.width, page.height, QImage::Format_Grayscale8);
    for (int y = 0; y < page.height; ++y)
        std::copy_n(page.pixels.data() + size_t(y) * page.width, page.width, img.scanLine(y));
    return img;
}

class OutputTrayWindow : public QDialog {
public:
    OutputTrayWindow(QWidget* owner, Application& app) : QDialog(owner), app_(app), preview_(&fonts_) {
        setWindowTitle(QStringLiteral("Output Tray"));
        setAttribute(Qt::WA_DeleteOnClose);
        resize(1000, 640);

        list_ = new QTreeWidget(this);
        list_->setColumnCount(4);
        list_->setHeaderLabels({QStringLiteral("Printed"), QStringLiteral("Title"), QStringLiteral("Pages"),
                                QStringLiteral("Source")});
        list_->setRootIsDecorated(false);
        list_->setUniformRowHeights(true);
        list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        list_->header()->setStretchLastSection(false);
        list_->header()->setSectionResizeMode(1, QHeaderView::Stretch);

        page_label_ = new QLabel(this);
        prev_ = new QPushButton(QStringLiteral("< Previous"), this);
        next_ = new QPushButton(QStringLiteral("Next >"), this);
        image_ = new QLabel(this);
        image_->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
        image_->setBackgroundRole(QPalette::Dark);
        scroll_ = new QScrollArea(this);
        scroll_->setWidget(image_);
        scroll_->setWidgetResizable(true);
        scroll_->setBackgroundRole(QPalette::Dark);

        auto* nav = new QHBoxLayout;
        nav->addWidget(prev_);
        nav->addWidget(page_label_, 1, Qt::AlignCenter);
        nav->addWidget(next_);
        auto* right = new QWidget(this);
        auto* rl = new QVBoxLayout(right);
        rl->setContentsMargins(0, 0, 0, 0);
        rl->addLayout(nav);
        rl->addWidget(scroll_, 1);

        auto* split = new QSplitter(this);
        split->addWidget(list_);
        split->addWidget(right);
        split->setStretchFactor(0, 2);
        split->setStretchFactor(1, 3);

        print_ = new QPushButton(QStringLiteral("&Print..."), this);
        save_ = new QPushButton(QStringLiteral("&Save Raw..."), this);
        read_ = new QPushButton(QStringLiteral("Mark &Read"), this);
        unread_ = new QPushButton(QStringLiteral("Mark &Unread"), this);
        delete_ = new QPushButton(QStringLiteral("&Delete"), this);
        clear_ = new QPushButton(QStringLiteral("Clear &Tray..."), this);
        auto* close = new QPushButton(QStringLiteral("Close"), this);
        auto* buttons = new QHBoxLayout;
        for (QPushButton* b : {print_, save_, read_, unread_, delete_, clear_}) buttons->addWidget(b);
        buttons->addStretch(1);
        buttons->addWidget(close);

        auto* layout = new QVBoxLayout(this);
        layout->addWidget(split, 1);
        layout->addLayout(buttons);

        QObject::connect(list_, &QTreeWidget::itemSelectionChanged, this, [this] { selection_changed(); });
        QObject::connect(prev_, &QPushButton::clicked, this, [this] { turn(-1); });
        QObject::connect(next_, &QPushButton::clicked, this, [this] { turn(+1); });
        QObject::connect(print_, &QPushButton::clicked, this, [this] { guarded(this, [this] { print(); }); });
        QObject::connect(save_, &QPushButton::clicked, this, [this] { guarded(this, [this] { save_raw(); }); });
        QObject::connect(read_, &QPushButton::clicked, this, [this] { mark(false); });
        QObject::connect(unread_, &QPushButton::clicked, this, [this] { mark(true); });
        QObject::connect(delete_, &QPushButton::clicked, this, [this] { remove(); });
        QObject::connect(clear_, &QPushButton::clicked, this, [this] { clear(); });
        QObject::connect(close, &QPushButton::clicked, this, [this] { this->close(); });
        auto* del = new QShortcut(QKeySequence::Delete, list_);
        QObject::connect(del, &QShortcut::activated, this, [this] { remove(); });

        QObject::connect(&timer_, &QTimer::timeout, this, [this] { poll(); });
        timer_.start(250);
        poll();
        update_buttons();
    }

protected:
    void resizeEvent(QResizeEvent* e) override {
        QDialog::resizeEvent(e);
        show_page();
    }

private:
    std::vector<std::string> selected_ids() const {
        std::vector<std::string> ids;
        for (QTreeWidgetItem* item : list_->selectedItems()) ids.push_back(us(item->data(0, Qt::UserRole).toString()));
        return ids;
    }

    // The tray the application points at now (a profile switch changes it),
    // and its list when it changed.
    void poll() {
        std::shared_ptr<OutputTray> tray = app_.output_tray();
        if (tray != tray_) {
            tray_ = tray;
            seen_ = 0;
            preview_.show(nullptr, "");
            setWindowTitle(tray_ ? QStringLiteral("Output Tray - %1").arg(qs(tray_->dir())) : QStringLiteral("Output Tray"));
        }
        if (tray_ && tray_->generation() != seen_) {
            seen_ = tray_->generation();
            fill();
        }
        if (preview_.generation() != preview_seen_) {
            preview_seen_ = preview_.generation();
            page_ = 0;
            show_page();
        }
    }

    void fill() {
        const std::vector<std::string> keep = selected_ids();
        const std::set<std::string> selected(keep.begin(), keep.end());
        const QSignalBlocker block(list_);
        list_->clear();
        const auto rows = tray_ ? tray_rows(tray_->jobs()) : std::vector<TrayRow>();
        for (const TrayRow& r : rows) {
            auto* item = new QTreeWidgetItem(list_, {qs(r.when), qs(r.title), qs(r.pages), qs(r.source)});
            item->setData(0, Qt::UserRole, qs(r.id));
            item->setToolTip(1, qs(r.title + "\n" + r.size));
            if (r.unread) {
                QFont f = item->font(0);
                f.setBold(true);
                for (int c = 0; c < 4; ++c) item->setFont(c, f);
            }
            if (selected.count(r.id)) item->setSelected(true);
        }
        for (int c : {0, 2, 3}) list_->resizeColumnToContents(c);
        update_buttons();
        // A job shown in the preview that is no longer selected (deleted):
        // show nothing. The selection after the reload, not before it.
        const std::vector<std::string> now = selected_ids();
        if (!preview_.id().empty() && std::find(now.begin(), now.end(), preview_.id()) == now.end())
            selection_changed();
    }

public:
    void set_printer_lookup(std::function<ProfilePrinter(const std::string&)> f) {
        printer_for_ = std::move(f);
        refresh_look();
    }

    // The printer settings of printout `id`; the defaults without a lookup.
    PrinterLook look_for(const std::string& id) const {
        TrayJob job;
        if (!printer_for_ || !tray_ || id.empty() || !tray_->find(id, job)) return PrinterLook();
        return printer_look(printer_for_(job.source));
    }

    void refresh_look() {
        if (preview_.id().empty()) return;
        look_ = look_for(preview_.id());
        fonts_.set_choice(look_.fonts);
        preview_.show(tray_, preview_.id());   // rendered again with the fonts
    }

private:

    void selection_changed() {
        const std::vector<std::string> ids = selected_ids();
        update_buttons();
        const std::string id = ids.size() == 1 ? ids[0] : std::string();
        if (id == preview_.id()) return;
        look_ = look_for(id);
        fonts_.set_choice(look_.fonts);
        preview_.show(tray_, id);
        if (!id.empty() && tray_) {
            TrayJob job;
            std::string error;
            if (tray_->find(id, job) && job.unread) tray_->set_unread({id}, false, error);   // read once shown
        }
    }

    void update_buttons() {
        const size_t n = list_->selectedItems().size();
        print_->setEnabled(n > 0);
        save_->setEnabled(n == 1);
        read_->setEnabled(n > 0);
        unread_->setEnabled(n > 0);
        delete_->setEnabled(n > 0);
        clear_->setEnabled(list_->topLevelItemCount() > 0);
    }

    void turn(int by) {
        page_ += by;
        show_page();
    }

    void show_page() {
        const auto state = preview_.state();
        const TrayPreview::Pages pages = preview_.pages();
        const int count = pages ? int(pages->size()) : 0;
        if (page_ >= count) page_ = count - 1;
        if (page_ < 0) page_ = 0;
        prev_->setEnabled(page_ > 0);
        next_->setEnabled(page_ + 1 < count);
        if (state == TrayPreview::State::Rendering) {
            page_label_->setText(QStringLiteral("Rendering..."));
            image_->clear();
            return;
        }
        if (state == TrayPreview::State::Failed) {
            page_label_->setText(qs("Cannot show this job: " + preview_.error()));
            image_->clear();
            return;
        }
        if (!count) {
            page_label_->setText(list_->selectedItems().size() > 1 ? QStringLiteral("%1 jobs selected")
                                                                         .arg(list_->selectedItems().size())
                                                                   : QString());
            image_->clear();
            return;
        }
        page_label_->setText(QStringLiteral("Page %1 of %2").arg(page_ + 1).arg(count));
        const qreal dpr = devicePixelRatioF();
        // The viewport less a vertical scroll bar's width: a page taller than
        // the window gets one, and must not then need a horizontal one too.
        const int bar = style()->pixelMetric(QStyle::PM_ScrollBarExtent);
        const int w = std::max(100, int((scroll_->viewport()->width() - bar - 4) * dpr));
        const pcl::Page& page = (*pages)[size_t(page_)];
        const GreyImage g = scale_page(page, w, 1 << 20);
        // Listing paper under a fanfold page (tray/paper.hpp); a cut sheet grey.
        QPixmap pm = page.fanfold
                         ? QPixmap::fromImage(rgb_qimage(page_on_paper(g, page, look_.paper, page_ + 1, &fonts_)))
                         : QPixmap::fromImage(
                               QImage(g.pixels.data(), g.width, g.height, g.width, QImage::Format_Grayscale8).copy());
        pm.setDevicePixelRatio(dpr);
        image_->setPixmap(pm);
    }

    void mark(bool unread) {
        if (!tray_) return;
        std::string error;
        if (!tray_->set_unread(selected_ids(), unread, error)) error_box(this, error);
    }

    void remove() {
        const std::vector<std::string> ids = selected_ids();
        if (!tray_ || ids.empty()) return;
        const std::string q = ids.size() == 1 ? "Delete the selected printout?"
                                              : format("Delete the %zu selected printouts?", ids.size());
        if (!ask_yes_no(this, q, true, true)) return;
        std::string error;
        if (!tray_->remove(ids, error)) error_box(this, error);
    }

    void clear() {
        if (!tray_ || tray_->jobs().empty()) return;
        if (!ask_yes_no(this, format("Delete all %zu printouts in the tray?", tray_->jobs().size()), true, true))
            return;
        std::string error;
        if (!tray_->clear(error)) error_box(this, error);
    }

    void save_raw() {
        const std::vector<std::string> ids = selected_ids();
        TrayJob job;
        if (!tray_ || ids.size() != 1 || !tray_->find(ids[0], job)) return;
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save Raw Printer Output"),
                                                          qs(tray_save_name(job)),
                                                          QStringLiteral("Printer output (*.prn);;All files (*)"));
        if (path.isEmpty()) return;
        std::vector<uint8_t> bytes;
        std::string error;
        if (!tray_->read_job_bytes(job.id, bytes, error)) {
            error_box(this, error);
            return;
        }
        std::ofstream out(path_from_utf8_q(path), std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        if (!out) error_box(this, "Cannot write " + us(path));
    }

    static std::filesystem::path path_from_utf8_q(const QString& p) { return std::filesystem::path(p.toStdWString()); }

    // The selected jobs through the system's print dialog: each page drawn
    // to fit the printer's page, aspect kept.
    void print() {
        const std::vector<std::string> ids = selected_ids();
        if (!tray_ || ids.empty()) return;
        QPrinter printer(QPrinter::HighResolution);
        printer.setDocName(qs(tray_print_title(*tray_, ids)));   // what Save as PDF offers
        QPrintDialog dialog(&printer, this);
        dialog.setWindowTitle(ids.size() == 1 ? QStringLiteral("Print Printout")
                                              : QStringLiteral("Print %1 Printouts").arg(ids.size()));
        if (dialog.exec() != QDialog::Accepted) return;
        QPainter painter;
        bool first = true;
        // Oldest first: the order they were printed in.
        for (auto it = ids.rbegin(); it != ids.rend(); ++it) {
            std::vector<pcl::Page> pages;
            std::string error;
            const PrinterLook look = look_for(*it);
            fonts_.set_choice(look.fonts);
            if (!TrayPreview::render(*tray_, *it, &fonts_, pages, error)) {
                error_box(this, error);
                break;
            }
            int number = 0;
            for (const pcl::Page& page : pages) {
                ++number;
                // Pages are upright (TrayPreview::render): each asks for its
                // own orientation, so a PDF gets landscape pages the right
                // way up. A change takes effect on the next page.
                printer.setPageOrientation(is_landscape(page) ? QPageLayout::Landscape : QPageLayout::Portrait);
                if (first) {
                    if (!painter.begin(&printer)) {
                        error_box(this, "The printer could not be started.");
                        return;
                    }
                    painter.setRenderHint(QPainter::SmoothPixmapTransform);
                } else {
                    printer.newPage();
                }
                first = false;
                // A fanfold page on its listing paper, in colour.
                const QImage img = page.fanfold
                                       ? rgb_qimage(page_on_paper(page, look.paper, number, &fonts_, 1 << 20, 1 << 20))
                                       : page_image(page);
                const QRect area = painter.viewport();
                QSize size = img.size();
                size.scale(area.size(), Qt::KeepAspectRatio);
                painter.drawImage(QRect(area.topLeft(), size), img);
            }
        }
        if (!first) painter.end();
    }

    Application& app_;
    std::shared_ptr<OutputTray> tray_;
    uint64_t seen_ = 0;
    std::function<ProfilePrinter(const std::string&)> printer_for_;
    PrinterLook look_;       // of the printout the preview shows
    QtPrinterFonts fonts_;   // the host's faces (tray/host_fonts.hpp); before preview_, which uses them
    TrayPreview preview_;
    uint64_t preview_seen_ = 0;
    int page_ = 0;
    QTreeWidget* list_;
    QLabel* page_label_;
    QPushButton *prev_, *next_;
    QLabel* image_;
    QScrollArea* scroll_;
    QPushButton *print_, *save_, *read_, *unread_, *delete_, *clear_;
    QTimer timer_;
};

} // namespace

namespace {
QPointer<OutputTrayWindow>& tray_window() {
    static QPointer<OutputTrayWindow> window;   // one per process: em34xx-qt has one main window
    return window;
}
} // namespace

void refresh_output_tray() {
    if (QPointer<OutputTrayWindow>& window = tray_window()) window->refresh_look();
}

void show_output_tray(QWidget* owner, Application& app,
                      std::function<ProfilePrinter(const std::string& source)> printer_for) {
    QPointer<OutputTrayWindow>& window = tray_window();
    if (!window) {
        window = new OutputTrayWindow(owner, app);
        window->set_printer_lookup(std::move(printer_for));
    }
    window->show();
    window->raise();
    window->activateWindow();
}

} // namespace em34xx::qt
