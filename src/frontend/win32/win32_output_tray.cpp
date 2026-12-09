// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/win32/win32_output_tray.hpp"

#include "app/application.hpp"
#include "app/printer_look.hpp"
#include "frontend/win32/resource.h"
#include "frontend/win32/win32_printer_fonts.hpp"
#include "tray/output_tray.hpp"
#include "tray/paper.hpp"
#include "tray/tray_render.hpp"
#include "tray/tray_view.hpp"
#include "util/strings.hpp"

#include <commctrl.h>
#include <cderr.h>
#include <commdlg.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace em34xx {
namespace win32 {

namespace {

const wchar_t kTrayClass[] = L"em34xxw.OutputTray";   // the dialog's own class (CLASS in em34xxw.rc)
const wchar_t kPageClass[] = L"em34xxw.TrayPage";     // the preview pane

constexpr UINT WM_APP_SELECTION = WM_APP + 1;   // the list's selection changed (coalesced)
constexpr UINT_PTR kTimerPoll = 1;
constexpr UINT kPollMs = 250;

// --- grey pictures for GDI -----------------------------------------------------

struct GreyBitmapInfo {
    BITMAPINFOHEADER header;
    RGBQUAD colors[256];
};

// An 8-bit DIB with a grey ramp (pcl::Page and GreyImage: 0 = black,
// 255 = paper), bottom-up (printer drivers handle that form best).
GreyBitmapInfo grey_info(int width, int height) {
    GreyBitmapInfo bi;
    ZeroMemory(&bi, sizeof bi);
    bi.header.biSize = sizeof bi.header;
    bi.header.biWidth = width;
    bi.header.biHeight = height;
    bi.header.biPlanes = 1;
    bi.header.biBitCount = 8;
    bi.header.biCompression = BI_RGB;
    bi.header.biClrUsed = 256;
    for (int i = 0; i < 256; ++i) {
        bi.colors[i].rgbRed = bi.colors[i].rgbGreen = bi.colors[i].rgbBlue = BYTE(i);
        bi.colors[i].rgbReserved = 0;
    }
    return bi;
}

// Rows top down, `width` bytes each -> DIB rows: bottom up, 32-bit aligned.
std::vector<uint8_t> dib_rows(const uint8_t* pixels, int width, int height) {
    const size_t stride = (size_t(width) + 3) & ~size_t(3);
    std::vector<uint8_t> out(stride * size_t(height), 255);
    for (int y = 0; y < height; ++y)
        std::memcpy(out.data() + size_t(height - 1 - y) * stride, pixels + size_t(y) * size_t(width), size_t(width));
    return out;
}

// A 24-bit DIB header for an RgbImage (listing paper, tray/paper.hpp).
BITMAPINFOHEADER rgb_info(int width, int height) {
    BITMAPINFOHEADER h;
    ZeroMemory(&h, sizeof h);
    h.biSize = sizeof h;
    h.biWidth = width;
    h.biHeight = height;
    h.biPlanes = 1;
    h.biBitCount = 24;
    h.biCompression = BI_RGB;
    return h;
}

// RGB rows top down -> 24-bit DIB rows: BGR, bottom up, 32-bit aligned.
std::vector<uint8_t> rgb_dib_rows(const RgbImage& img) {
    const size_t stride = (size_t(img.width) * 3 + 3) & ~size_t(3);
    std::vector<uint8_t> out(stride * size_t(img.height), 255);
    for (int y = 0; y < img.height; ++y) {
        const uint8_t* src = img.rgb.data() + size_t(y) * size_t(img.width) * 3;
        uint8_t* dst = out.data() + size_t(img.height - 1 - y) * stride;
        for (int x = 0; x < img.width; ++x) {
            dst[x * 3] = src[x * 3 + 2];
            dst[x * 3 + 1] = src[x * 3 + 1];
            dst[x * 3 + 2] = src[x * 3];
        }
    }
    return out;
}

// Draw DIB rows (grey 8-bit or colour 24-bit) stretched to w x h at (0, 0).
void stretch_rows(HDC dc, int w, int h, int width, int height, const std::vector<uint8_t>& rows, bool colour) {
    if (colour) {
        BITMAPINFOHEADER bi = rgb_info(width, height);
        StretchDIBits(dc, 0, 0, w, h, 0, 0, width, height, rows.data(), reinterpret_cast<BITMAPINFO*>(&bi),
                      DIB_RGB_COLORS, SRCCOPY);
    } else {
        GreyBitmapInfo bi = grey_info(width, height);
        StretchDIBits(dc, 0, 0, w, h, 0, 0, width, height, rows.data(), reinterpret_cast<BITMAPINFO*>(&bi),
                      DIB_RGB_COLORS, SRCCOPY);
    }
}

// --- the window ---------------------------------------------------------------------

class TrayWindow {
public:
    // Preview and print draw the printer's fonts with Windows' own
    // (win32_printer_fonts.hpp).
    explicit TrayWindow(Application& app) : app_(app), preview_(&fonts_) {}
    ~TrayWindow() {
        if (bold_) DeleteObject(bold_);
        if (devmode_) GlobalFree(devmode_);
        if (devnames_) GlobalFree(devnames_);
    }
    TrayWindow(const TrayWindow&) = delete;
    TrayWindow& operator=(const TrayWindow&) = delete;

    HWND dlg() const { return dlg_; }
    INT_PTR handle(UINT msg, WPARAM wp, LPARAM lp);
    LRESULT page_message(HWND pane, UINT msg, WPARAM wp, LPARAM lp);

    void init(HWND dlg);
    // The printer settings of printouts (Profile::printer_for); refresh_look
    // shows the previewed printout again after they changed.
    void set_printer_lookup(std::function<ProfilePrinter(const std::string&)> f);
    void refresh_look();

private:
    void layout(int cx, int cy);
    int dlu_x(int v) const {
        RECT r{0, 0, v, 0};
        MapDialogRect(dlg_, &r);
        return r.right;
    }
    int dlu_y(int v) const {
        RECT r{0, 0, 0, v};
        MapDialogRect(dlg_, &r);
        return r.bottom;
    }
    HWND item(int id) const { return GetDlgItem(dlg_, id); }
    void enable(int id, bool on) const { EnableWindow(item(id), on ? TRUE : FALSE); }

    std::vector<std::string> selected_ids() const;
    size_t selected_count() const { return size_t(ListView_GetSelectedCount(list_)); }
    void poll();
    void fill();
    void size_columns();
    void selection_changed();
    PrinterLook look_for(const std::string& id) const;
    void update_buttons();
    void turn(int by);
    void show_page();
    void mark(bool unread);
    void remove();
    void clear();
    void save_raw();
    void print();
    LRESULT list_notify(NMHDR* n);

    // The preview pane.
    void update_picture();   // rescale for the pane's width when needed; scroll range
    void scroll_to(int y);
    void paint_page(HWND pane);

    Application& app_;
    HWND dlg_ = nullptr;
    HWND list_ = nullptr;
    HWND pane_ = nullptr;
    HFONT bold_ = nullptr;
    std::shared_ptr<OutputTray> tray_;
    bool have_tray_ = false;   // poll() has looked at app_.output_tray() once
    uint64_t seen_ = 0;
    std::vector<TrayRow> rows_;   // the list's rows, in list order (newest first)
    bool filling_ = false;
    bool selection_posted_ = false;
    std::function<ProfilePrinter(const std::string&)> printer_for_;
    PrinterLook look_;          // of the printout the preview shows
    Win32PrinterFonts fonts_;   // the host's faces; before preview_, which uses them
    TrayPreview preview_;
    uint64_t preview_seen_ = 0;
    int page_ = 0;
    // The picture in the pane: the shown page scaled to the pane's width.
    TrayPreview::Pages pic_pages_;
    int pic_page_ = -1;
    int pic_for_width_ = 0;
    int pic_w_ = 0, pic_h_ = 0;
    std::vector<uint8_t> pic_rows_;   // DIB rows
    bool pic_colour_ = false;          // 24-bit (listing paper) rows, else 8-bit grey
    int scroll_y_ = 0;
    HGLOBAL devmode_ = nullptr;   // the print dialog's last choice
    HGLOBAL devnames_ = nullptr;
};

TrayWindow* g_window = nullptr;   // one per process: em34xxw has one main window

TrayWindow* window_of(HWND dlg) { return reinterpret_cast<TrayWindow*>(GetWindowLongPtrW(dlg, DWLP_USER)); }

INT_PTR CALLBACK tray_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        auto* w = reinterpret_cast<TrayWindow*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, reinterpret_cast<LONG_PTR>(w));
        w->init(dlg);
        return TRUE;
    }
    TrayWindow* w = window_of(dlg);
    if (!w) return FALSE;
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(dlg, DWLP_USER, 0);
        if (g_window == w) g_window = nullptr;
        delete w;
        return FALSE;
    }
    return w->handle(msg, wp, lp);
}

LRESULT CALLBACK page_proc(HWND pane, UINT msg, WPARAM wp, LPARAM lp) {
    // Created with the dialog, before WM_INITDIALOG: no window yet.
    TrayWindow* w = window_of(GetParent(pane));
    if (!w) return DefWindowProcW(pane, msg, wp, lp);
    return guarded(pane, LRESULT(0), [&] { return w->page_message(pane, msg, wp, lp); });
}

bool register_classes(HINSTANCE instance) {
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = DefDlgProcW;
    wc.cbWndExtra = DLGWINDOWEXTRA;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kTrayClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    ZeroMemory(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = page_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;   // painted
    wc.lpszClassName = kPageClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    done = true;
    return true;
}

// Beside the main window: on its right when there is room on its monitor,
// else on its left, else as far right as the work area allows.
void place_beside(HWND w, HWND owner) {
    RECT o, r;
    if (!owner || !GetWindowRect(owner, &o) || !GetWindowRect(w, &r)) return;
    MONITORINFO mi;
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi)) return;
    const RECT& wa = mi.rcWork;
    const int ww = std::min(int(r.right - r.left), int(wa.right - wa.left));
    const int wh = std::min(int(r.bottom - r.top), int(wa.bottom - wa.top));
    int x = o.right;
    if (x + ww > wa.right) x = o.left - ww;
    if (x < wa.left) x = wa.right - ww;
    const int y = std::max(int(wa.top), std::min(int(o.top), int(wa.bottom) - wh));
    SetWindowPos(w, nullptr, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
}

// --- set-up and layout -------------------------------------------------------------

void TrayWindow::init(HWND dlg) {
    dlg_ = dlg;
    list_ = item(IDC_TRAY_LIST);
    pane_ = item(IDC_TRAY_PAGE);
    ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
    const wchar_t* titles[4] = {L"Printed", L"Title", L"Pages", L"Source"};
    for (int c = 0; c < 4; ++c) {
        LVCOLUMNW col;
        ZeroMemory(&col, sizeof col);
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<wchar_t*>(titles[c]);
        col.cx = dlu_x(c == 1 ? 120 : 40);
        col.iSubItem = c;
        ListView_InsertColumn(list_, c, &col);
    }
    // Unread jobs in bold (NM_CUSTOMDRAW).
    if (HFONT f = reinterpret_cast<HFONT>(SendMessageW(list_, WM_GETFONT, 0, 0))) {
        LOGFONTW lf;
        if (GetObjectW(f, sizeof lf, &lf)) {
            lf.lfWeight = FW_BOLD;
            bold_ = CreateFontIndirectW(&lf);
        }
    }
    RECT c;
    GetClientRect(dlg_, &c);
    layout(c.right, c.bottom);
    SetTimer(dlg_, kTimerPoll, kPollMs, nullptr);
    poll();
    update_buttons();
    show_page();
}

void TrayWindow::layout(int cx, int cy) {
    if (!list_) return;
    const int mx = dlu_x(7), my = dlu_y(7), bw = dlu_x(60), bh = dlu_y(14), gap = dlu_x(4);
    const int by = cy - my - bh;
    HDWP d = BeginDeferWindowPos(16);
    auto put = [&](int id, int x, int y, int w, int h) {
        if (d) d = DeferWindowPos(d, item(id), nullptr, x, y, std::max(0, w), std::max(0, h), SWP_NOZORDER);
    };
    const int buttons[] = {IDC_TRAY_PRINT, IDC_TRAY_SAVE, IDC_TRAY_READ, IDC_TRAY_UNREAD, IDC_TRAY_DELETE,
                           IDC_TRAY_CLEAR};
    int x = mx;
    for (int id : buttons) {
        put(id, x, by, bw, bh);
        x += bw + gap;
    }
    put(IDCANCEL, cx - mx - bw, by, bw, bh);
    const int top = my, bottom = by - my;
    const int lw = (cx - 3 * mx) * 2 / 5;
    put(IDC_TRAY_LIST, mx, top, lw, bottom - top);
    const int rx = mx + lw + mx, rw = cx - rx - mx;
    put(IDC_TRAY_PREV, rx, top, bw, bh);
    put(IDC_TRAY_NEXT, rx + rw - bw, top, bw, bh);
    put(IDC_TRAY_PAGE_LABEL, rx + bw + gap, top, rw - 2 * (bw + gap), bh);
    const int py = top + bh + dlu_y(4);
    put(IDC_TRAY_PAGE, rx, py, rw, bottom - py);
    if (d) EndDeferWindowPos(d);
    size_columns();
    InvalidateRect(item(IDC_TRAY_PAGE_LABEL), nullptr, TRUE);
}

// Printed, Pages and Source fit their text (in bold: unread rows are);
// Title takes the rest.
void TrayWindow::size_columns() {
    HDC dc = GetDC(list_);
    if (!dc) return;
    const HGDIOBJ old = SelectObject(dc, bold_ ? static_cast<HGDIOBJ>(bold_)
                                               : reinterpret_cast<HGDIOBJ>(SendMessageW(list_, WM_GETFONT, 0, 0)));
    auto text_width = [&](const std::string& s) {
        const std::wstring w = widen(s);
        SIZE size{0, 0};
        GetTextExtentPoint32W(dc, w.c_str(), int(w.size()), &size);
        return int(size.cx);
    };
    const int pad = dlu_x(10);
    int widths[4] = {text_width("Printed"), 0, text_width("Pages"), text_width("Source")};
    for (const TrayRow& r : rows_) {
        widths[0] = std::max(widths[0], text_width(r.when));
        widths[2] = std::max(widths[2], text_width(r.pages));
        widths[3] = std::max(widths[3], text_width(r.source));
    }
    SelectObject(dc, old);
    ReleaseDC(list_, dc);
    RECT c;
    GetClientRect(list_, &c);
    int rest = c.right;
    for (int col : {0, 2, 3}) {
        ListView_SetColumnWidth(list_, col, widths[col] + pad);
        rest -= widths[col] + pad;
    }
    ListView_SetColumnWidth(list_, 1, std::max(dlu_x(60), rest));
}

// --- the list ------------------------------------------------------------------------

std::vector<std::string> TrayWindow::selected_ids() const {
    std::vector<std::string> ids;
    for (int i = ListView_GetNextItem(list_, -1, LVNI_SELECTED); i >= 0; i = ListView_GetNextItem(list_, i, LVNI_SELECTED))
        if (size_t(i) < rows_.size()) ids.push_back(rows_[size_t(i)].id);
    return ids;
}

// The tray the application points at now (a profile switch changes it),
// and its list when it changed.
void TrayWindow::poll() {
    const std::shared_ptr<OutputTray> tray = app_.output_tray();
    if (tray != tray_ || !have_tray_) {
        have_tray_ = true;
        tray_ = tray;
        seen_ = 0;
        preview_.show(nullptr, "");
        SetWindowTextW(dlg_, widen(tray_ ? "Output Tray - " + tray_->dir() : std::string("Output Tray")).c_str());
        fill();
    }
    if (tray_ && tray_->generation() != seen_) {
        seen_ = tray_->generation();
        fill();
    }
    if (preview_.generation() != preview_seen_) {
        preview_seen_ = preview_.generation();
        page_ = 0;
        scroll_y_ = 0;
        show_page();
    }
}

void TrayWindow::fill() {
    const std::vector<std::string> keep = selected_ids();
    const std::set<std::string> selected(keep.begin(), keep.end());
    std::vector<TrayRow> rows = tray_ ? tray_rows(tray_->jobs()) : std::vector<TrayRow>();
    bool same = rows.size() == rows_.size();
    for (size_t i = 0; same && i < rows.size(); ++i) same = rows[i].id == rows_[i].id;
    filling_ = true;
    if (same) {
        // The same jobs (read / unread changed): update the rows in place,
        // keeping the scroll position and focus.
        for (size_t i = 0; i < rows.size(); ++i) {
            const std::string* texts[4] = {&rows[i].when, &rows[i].title, &rows[i].pages, &rows[i].source};
            for (int c = 0; c < 4; ++c) {
                std::wstring w = widen(*texts[c]);
                ListView_SetItemText(list_, int(i), c, &w[0]);
            }
        }
        rows_ = std::move(rows);
        if (!rows_.empty()) ListView_RedrawItems(list_, 0, int(rows_.size()) - 1);
    } else {
        rows_ = std::move(rows);
        SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(list_);
        for (size_t i = 0; i < rows_.size(); ++i) {
            const TrayRow& r = rows_[i];
            std::wstring w = widen(r.when);
            LVITEMW it;
            ZeroMemory(&it, sizeof it);
            it.mask = LVIF_TEXT;
            it.iItem = int(i);
            it.pszText = &w[0];
            const int row = ListView_InsertItem(list_, &it);
            const std::string* texts[3] = {&r.title, &r.pages, &r.source};
            for (int c = 1; c < 4; ++c) {
                std::wstring t = widen(*texts[c - 1]);
                ListView_SetItemText(list_, row, c, &t[0]);
            }
            if (selected.count(r.id)) ListView_SetItemState(list_, row, LVIS_SELECTED, LVIS_SELECTED);
        }
        SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list_, nullptr, TRUE);
    }
    filling_ = false;
    size_columns();
    // A job shown in the preview that is gone (deleted): show nothing.
    selection_changed();
}

void TrayWindow::set_printer_lookup(std::function<ProfilePrinter(const std::string&)> f) {
    printer_for_ = std::move(f);
    refresh_look();
}

// The printer settings of printout `id`; the defaults without a lookup.
PrinterLook TrayWindow::look_for(const std::string& id) const {
    TrayJob job;
    if (!printer_for_ || !tray_ || id.empty() || !tray_->find(id, job)) return PrinterLook();
    return printer_look(printer_for_(job.source));
}

void TrayWindow::refresh_look() {
    if (preview_.id().empty()) return;
    look_ = look_for(preview_.id());
    fonts_.set_choice(look_.fonts);
    pic_pages_.reset();
    preview_.show(tray_, preview_.id());   // rendered again with the fonts
    show_page();
}

void TrayWindow::selection_changed() {
    selection_posted_ = false;
    update_buttons();
    const std::vector<std::string> ids = selected_ids();
    const std::string id = ids.size() == 1 ? ids[0] : std::string();
    if (id == preview_.id()) {
        show_page();   // "N jobs selected"
        return;
    }
    look_ = look_for(id);
    fonts_.set_choice(look_.fonts);
    preview_.show(tray_, id);
    if (!id.empty() && tray_) {
        TrayJob job;
        std::string error;
        if (tray_->find(id, job) && job.unread) tray_->set_unread({id}, false, error);   // read once shown
    }
}

void TrayWindow::update_buttons() {
    const size_t n = selected_count();
    enable(IDC_TRAY_PRINT, n > 0);
    enable(IDC_TRAY_SAVE, n == 1);
    enable(IDC_TRAY_READ, n > 0);
    enable(IDC_TRAY_UNREAD, n > 0);
    enable(IDC_TRAY_DELETE, n > 0);
    enable(IDC_TRAY_CLEAR, !rows_.empty());
}

LRESULT TrayWindow::list_notify(NMHDR* n) {
    switch (n->code) {
    case LVN_ITEMCHANGED: {
        const NMLISTVIEW* lv = reinterpret_cast<const NMLISTVIEW*>(n);
        if (!filling_ && (lv->uChanged & LVIF_STATE) && ((lv->uOldState ^ lv->uNewState) & LVIS_SELECTED) &&
            !selection_posted_) {
            // One notification per row: handle the change once.
            selection_posted_ = true;
            PostMessageW(dlg_, WM_APP_SELECTION, 0, 0);
        }
        return 0;
    }
    case LVN_KEYDOWN: {
        const NMLVKEYDOWN* k = reinterpret_cast<const NMLVKEYDOWN*>(n);
        if (k->wVKey == VK_DELETE) remove();
        else if (k->wVKey == 'A' && GetKeyState(VK_CONTROL) < 0)
            ListView_SetItemState(list_, -1, LVIS_SELECTED, LVIS_SELECTED);
        return 0;
    }
    case LVN_GETINFOTIPW: {
        NMLVGETINFOTIPW* tip = reinterpret_cast<NMLVGETINFOTIPW*>(n);
        if (tip->iItem >= 0 && size_t(tip->iItem) < rows_.size() && tip->pszText && tip->cchTextMax > 0) {
            const TrayRow& r = rows_[size_t(tip->iItem)];
            const std::wstring w = widen(r.title + "\n" + r.size);
            lstrcpynW(tip->pszText, w.c_str(), tip->cchTextMax);
        }
        return 0;
    }
    case NM_CUSTOMDRAW: {
        NMLVCUSTOMDRAW* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(n);
        if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        // The font per item and per subitem (CDRF_NEWFONT). Observed: wine
        // 9.0's list view asks but draws with its own font regardless.
        if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT ||
            cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
            const size_t i = size_t(cd->nmcd.dwItemSpec);
            const bool bold = bold_ && i < rows_.size() && rows_[i].unread;
            HFONT normal = reinterpret_cast<HFONT>(SendMessageW(list_, WM_GETFONT, 0, 0));
            if (bold || normal) SelectObject(cd->nmcd.hdc, bold ? bold_ : normal);
            return CDRF_NEWFONT | CDRF_NOTIFYSUBITEMDRAW;
        }
        return CDRF_DODEFAULT;
    }
    default: return 0;
    }
}

// --- the preview ----------------------------------------------------------------------

void TrayWindow::turn(int by) {
    page_ += by;
    scroll_y_ = 0;
    show_page();
}

void TrayWindow::show_page() {
    const TrayPreview::State state = preview_.state();
    const TrayPreview::Pages pages = preview_.pages();
    const int count = pages ? int(pages->size()) : 0;
    if (page_ >= count) page_ = count - 1;
    if (page_ < 0) page_ = 0;
    enable(IDC_TRAY_PREV, page_ > 0);
    enable(IDC_TRAY_NEXT, page_ + 1 < count);
    std::string label;
    if (state == TrayPreview::State::Rendering) label = "Rendering...";
    else if (state == TrayPreview::State::Failed) label = "Cannot show this job: " + preview_.error();
    else if (count) label = format("Page %d of %d", page_ + 1, count);
    else if (selected_count() > 1) label = format("%zu jobs selected", selected_count());
    SetWindowTextW(item(IDC_TRAY_PAGE_LABEL), widen(label).c_str());
    update_picture();
    InvalidateRect(pane_, nullptr, TRUE);
}

void TrayWindow::update_picture() {
    RECT c;
    GetClientRect(pane_, &c);
    const int pad = dlu_x(4);
    const TrayPreview::Pages pages =
        preview_.state() == TrayPreview::State::Ready ? preview_.pages() : TrayPreview::Pages();
    const int width = std::max(100, int(c.right) - 2 * pad);
    if (!pages || page_ >= int(pages->size())) {
        pic_pages_.reset();
        pic_page_ = -1;
        pic_w_ = pic_h_ = 0;
        pic_rows_.clear();
    } else if (pages != pic_pages_ || page_ != pic_page_ || width != pic_for_width_) {
        const pcl::Page& page = (*pages)[size_t(page_)];
        const GreyImage g = scale_page(page, width, 1 << 20);
        pic_pages_ = pages;
        pic_page_ = page_;
        pic_for_width_ = width;
        pic_w_ = g.width;
        pic_h_ = g.height;
        // Listing paper under a fanfold page (tray/paper.hpp); a cut sheet grey.
        pic_colour_ = page.fanfold;
        pic_rows_ = page.fanfold ? rgb_dib_rows(page_on_paper(g, page, look_.paper, page_ + 1, &fonts_))
                                 : dib_rows(g.pixels.data(), g.width, g.height);
    }
    // The vertical scroll bar, always there (disabled when the page fits)
    // so the pane's width does not change with it.
    SCROLLINFO si;
    ZeroMemory(&si, sizeof si);
    si.cbSize = sizeof si;
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_DISABLENOSCROLL;
    si.nMin = 0;
    si.nMax = pic_h_ ? pic_h_ + 2 * pad - 1 : 0;
    si.nPage = UINT(std::max(0, int(c.bottom)));
    SetScrollInfo(pane_, SB_VERT, &si, FALSE);
    scroll_to(scroll_y_);
}

void TrayWindow::scroll_to(int y) {
    RECT c;
    GetClientRect(pane_, &c);
    const int total = pic_h_ ? pic_h_ + 2 * dlu_x(4) : 0;
    y = std::max(0, std::min(y, total - int(c.bottom)));
    if (y != scroll_y_) InvalidateRect(pane_, nullptr, FALSE);
    scroll_y_ = y;
    SCROLLINFO si;
    ZeroMemory(&si, sizeof si);
    si.cbSize = sizeof si;
    si.fMask = SIF_POS | SIF_DISABLENOSCROLL;
    si.nPos = scroll_y_;
    SetScrollInfo(pane_, SB_VERT, &si, TRUE);
}

void TrayWindow::paint_page(HWND pane) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(pane, &ps);
    RECT c;
    GetClientRect(pane, &c);
    const HBRUSH back = GetSysColorBrush(COLOR_BTNSHADOW);
    if (pic_w_ > 0 && pic_h_ > 0) {
        const int pad = dlu_x(4);
        const int x = std::max(pad, int(c.right - pic_w_) / 2), y = pad - scroll_y_;
        GreyBitmapInfo grey = grey_info(pic_w_, pic_h_);
        BITMAPINFOHEADER colour = rgb_info(pic_w_, pic_h_);
        SetDIBitsToDevice(dc, x, y, DWORD(pic_w_), DWORD(pic_h_), 0, 0, 0, UINT(pic_h_), pic_rows_.data(),
                          pic_colour_ ? reinterpret_cast<BITMAPINFO*>(&colour) : reinterpret_cast<BITMAPINFO*>(&grey),
                          DIB_RGB_COLORS);
        const int saved = SaveDC(dc);
        ExcludeClipRect(dc, x, y, x + pic_w_, y + pic_h_);
        FillRect(dc, &c, back);
        RestoreDC(dc, saved);
    } else {
        FillRect(dc, &c, back);
    }
    EndPaint(pane, &ps);
}

LRESULT TrayWindow::page_message(HWND pane, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint_page(pane); return 0;
    case WM_SIZE:
        if (pane == pane_) update_picture();
        return 0;
    case WM_LBUTTONDOWN: SetFocus(pane); return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS;
    case WM_VSCROLL: {
        RECT c;
        GetClientRect(pane, &c);
        const int line = dlu_y(10);
        int y = scroll_y_;
        switch (LOWORD(wp)) {
        case SB_LINEUP: y -= line; break;
        case SB_LINEDOWN: y += line; break;
        case SB_PAGEUP: y -= c.bottom; break;
        case SB_PAGEDOWN: y += c.bottom; break;
        case SB_TOP: y = 0; break;
        case SB_BOTTOM: y = 1 << 30; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: {
            SCROLLINFO si;
            ZeroMemory(&si, sizeof si);
            si.cbSize = sizeof si;
            si.fMask = SIF_TRACKPOS;
            GetScrollInfo(pane, SB_VERT, &si);
            y = si.nTrackPos;
            break;
        }
        default: break;
        }
        scroll_to(y);
        return 0;
    }
    case WM_MOUSEWHEEL:
        scroll_to(scroll_y_ - GET_WHEEL_DELTA_WPARAM(wp) * 3 * dlu_y(10) / WHEEL_DELTA);
        return 0;
    case WM_KEYDOWN:
        switch (wp) {
        case VK_UP: SendMessageW(pane, WM_VSCROLL, SB_LINEUP, 0); return 0;
        case VK_DOWN: SendMessageW(pane, WM_VSCROLL, SB_LINEDOWN, 0); return 0;
        case VK_PRIOR: SendMessageW(pane, WM_VSCROLL, SB_PAGEUP, 0); return 0;
        case VK_NEXT: SendMessageW(pane, WM_VSCROLL, SB_PAGEDOWN, 0); return 0;
        case VK_HOME: SendMessageW(pane, WM_VSCROLL, SB_TOP, 0); return 0;
        case VK_END: SendMessageW(pane, WM_VSCROLL, SB_BOTTOM, 0); return 0;
        default: break;
        }
        break;
    default: break;
    }
    return DefWindowProcW(pane, msg, wp, lp);
}

// --- commands --------------------------------------------------------------------------

void TrayWindow::mark(bool unread) {
    if (!tray_) return;
    std::string error;
    if (!tray_->set_unread(selected_ids(), unread, error)) error_box(dlg_, error);
}

void TrayWindow::remove() {
    const std::vector<std::string> ids = selected_ids();
    if (!tray_ || ids.empty()) return;
    const std::string q = ids.size() == 1 ? "Delete the selected printout?"
                                          : format("Delete the %zu selected printouts?", ids.size());
    if (message_box(dlg_, q, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    std::string error;
    if (!tray_->remove(ids, error)) error_box(dlg_, error);
    poll();
}

void TrayWindow::clear() {
    if (!tray_ || tray_->jobs().empty()) return;
    if (message_box(dlg_, format("Delete all %zu printouts in the tray?", tray_->jobs().size()),
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    std::string error;
    if (!tray_->clear(error)) error_box(dlg_, error);
    poll();
}

void TrayWindow::save_raw() {
    const std::vector<std::string> ids = selected_ids();
    TrayJob job;
    if (!tray_ || ids.size() != 1 || !tray_->find(ids[0], job)) return;
    std::vector<wchar_t> path(32768, L'\0');
    const std::wstring name = widen(tray_save_name(job));
    lstrcpynW(path.data(), name.c_str(), int(path.size()));
    static const wchar_t filter[] = L"Printer output (*.prn)\0*.prn\0All files (*.*)\0*.*\0";
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = dlg_;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = path.data();
    ofn.nMaxFile = DWORD(path.size());
    ofn.lpstrTitle = L"Save Raw Printer Output";
    ofn.lpstrDefExt = L"prn";
    ofn.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;
    std::vector<uint8_t> bytes;
    std::string error;
    if (!tray_->read_job_bytes(job.id, bytes, error)) {
        error_box(dlg_, error);
        return;
    }
    HANDLE f = CreateFileW(path.data(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = f != INVALID_HANDLE_VALUE;
    size_t done = 0;
    while (ok && done < bytes.size()) {
        const DWORD chunk = DWORD(std::min<size_t>(bytes.size() - done, 1u << 20));
        DWORD wrote = 0;
        ok = WriteFile(f, bytes.data() + done, chunk, &wrote, nullptr) && wrote == chunk;
        done += wrote;
    }
    if (f != INVALID_HANDLE_VALUE && !CloseHandle(f)) ok = false;
    if (!ok) error_box(dlg_, "Cannot write " + narrow(path.data()));
}

// The selected jobs through the system's print dialog, oldest first, in one
// document: each 300 dpi page drawn to fit the printable area, aspect kept.
void TrayWindow::print() {
    const std::vector<std::string> ids = selected_ids();
    if (!tray_ || ids.empty()) return;
    PRINTDLGW pd;
    ZeroMemory(&pd, sizeof pd);
    pd.lStructSize = sizeof pd;
    pd.hwndOwner = dlg_;
    pd.hDevMode = devmode_;
    pd.hDevNames = devnames_;
    pd.Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE;
    pd.nCopies = 1;
    if (!PrintDlgW(&pd)) {
        devmode_ = pd.hDevMode;
        devnames_ = pd.hDevNames;
        if (const DWORD e = CommDlgExtendedError())
            error_box(dlg_, e == PDERR_NODEFAULTPRN ? std::string("No printer is installed.")
                                                    : format("The print dialog failed (error 0x%lx).", (unsigned long)e));
        return;
    }
    devmode_ = pd.hDevMode;
    devnames_ = pd.hDevNames;
    HDC dc = pd.hDC;
    if (!dc) return;
    const HCURSOR old_cursor = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    DOCINFOW di;
    ZeroMemory(&di, sizeof di);
    di.cbSize = sizeof di;
    const std::wstring doc_name = widen(tray_print_title(*tray_, ids));   // what Print to PDF offers
    di.lpszDocName = doc_name.c_str();
    std::string error;
    if (StartDocW(dc, &di) <= 0) {
        error = "The printer could not be started.";
    } else {
        // Pages are upright (TrayPreview::render): each page asks for its own
        // orientation (ResetDC between pages), so Microsoft Print to PDF
        // gives landscape pages the right way up.
        DEVMODEW* dm = devmode_ ? static_cast<DEVMODEW*>(GlobalLock(devmode_)) : nullptr;
        if (dm && !(dm->dmFields & DM_ORIENTATION)) {
            GlobalUnlock(devmode_);
            dm = nullptr;
        }
        bool ok = true;
        // Oldest first: the order they were printed in (the list is newest first).
        for (auto it = ids.rbegin(); ok && it != ids.rend(); ++it) {
            std::vector<pcl::Page> pages;
            const PrinterLook look = look_for(*it);
            fonts_.set_choice(look.fonts);
            if (!TrayPreview::render(*tray_, *it, &fonts_, pages, error)) {
                ok = false;
                break;
            }
            int number = 0;
            for (const pcl::Page& page : pages) {
                ++number;
                if (page.width <= 0 || page.height <= 0) continue;
                const short want = is_landscape(page) ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
                if (dm && dm->dmOrientation != want) {
                    dm->dmOrientation = want;
                    ResetDCW(dc, dm);
                }
                if (StartPage(dc) <= 0) {
                    error = "The printer did not accept a page.";
                    ok = false;
                    break;
                }
                const int area_w = GetDeviceCaps(dc, HORZRES), area_h = GetDeviceCaps(dc, VERTRES);
                SetStretchBltMode(dc, HALFTONE);
                SetBrushOrgEx(dc, 0, 0, nullptr);
                const double scale = std::min(double(area_w) / page.width, double(area_h) / page.height);
                const int w = std::max(1, int(page.width * scale)), h = std::max(1, int(page.height * scale));
                // A fanfold page on its listing paper, in colour.
                const std::vector<uint8_t> rows =
                    page.fanfold ? rgb_dib_rows(page_on_paper(page, look.paper, number, &fonts_, 1 << 20, 1 << 20))
                                 : dib_rows(page.pixels.data(), page.width, page.height);
                stretch_rows(dc, w, h, page.width, page.height, rows, page.fanfold);
                if (EndPage(dc) <= 0) {
                    error = "The printer did not accept a page.";
                    ok = false;
                    break;
                }
            }
        }
        // What was printed before a failure is kept (as the Qt window does).
        EndDoc(dc);
        if (dm) GlobalUnlock(devmode_);
    }
    DeleteDC(dc);
    SetCursor(old_cursor);
    if (!error.empty()) error_box(dlg_, error);
}

// --- messages ------------------------------------------------------------------------

INT_PTR TrayWindow::handle(UINT msg, WPARAM wp, LPARAM lp) {
    return guarded(dlg_, INT_PTR(FALSE), [&]() -> INT_PTR {
        switch (msg) {
        case WM_SIZE: layout(LOWORD(lp), HIWORD(lp)); return TRUE;
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mm = reinterpret_cast<MINMAXINFO*>(lp);
            RECT r{0, 0, dlu_x(7 * 64 + 14), dlu_y(180)};
            AdjustWindowRectEx(&r, DWORD(GetWindowLongW(dlg_, GWL_STYLE)), FALSE,
                               DWORD(GetWindowLongW(dlg_, GWL_EXSTYLE)));
            mm->ptMinTrackSize.x = r.right - r.left;
            mm->ptMinTrackSize.y = r.bottom - r.top;
            return TRUE;
        }
        case WM_TIMER:
            if (wp == kTimerPoll) poll();
            return TRUE;
        case WM_APP_SELECTION:
            if (selection_posted_) selection_changed();
            return TRUE;
        case WM_NOTIFY: {
            NMHDR* n = reinterpret_cast<NMHDR*>(lp);
            if (n->hwndFrom != list_) return FALSE;
            SetWindowLongPtrW(dlg_, DWLP_MSGRESULT, LONG_PTR(list_notify(n)));
            return TRUE;
        }
        case WM_COMMAND:
            switch (LOWORD(wp)) {
            case IDC_TRAY_PREV: turn(-1); break;
            case IDC_TRAY_NEXT: turn(+1); break;
            case IDC_TRAY_PRINT: print(); break;
            case IDC_TRAY_SAVE: save_raw(); break;
            case IDC_TRAY_READ: mark(false); break;
            case IDC_TRAY_UNREAD: mark(true); break;
            case IDC_TRAY_DELETE: remove(); break;
            case IDC_TRAY_CLEAR: clear(); break;
            case IDCANCEL: DestroyWindow(dlg_); break;   // Close, Escape
            default: break;                              // IDOK (Enter): nothing
            }
            return TRUE;
        case WM_CLOSE: DestroyWindow(dlg_); return TRUE;
        case WM_DESTROY: KillTimer(dlg_, kTimerPoll); return FALSE;
        default: return FALSE;
        }
    });
}

} // namespace

void refresh_output_tray() {
    if (g_window && IsWindow(g_window->dlg())) {
        g_window->refresh_look();
    }
}

void show_output_tray(HINSTANCE instance, HWND owner, Application& app,
                      std::function<ProfilePrinter(const std::string& source)> printer_for) {
    if (g_window && IsWindow(g_window->dlg())) {
        HWND w = g_window->dlg();
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
        SetFocus(GetDlgItem(w, IDC_TRAY_LIST));
        return;
    }
    if (!register_classes(instance)) {
        error_box(owner, "Cannot open the output tray (window class).");
        return;
    }
    auto* w = new TrayWindow(app);
    w->set_printer_lookup(std::move(printer_for));
    g_window = w;
    HWND dlg = CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_OUTPUT_TRAY), owner, guarded_dialog<tray_proc>,
                                  reinterpret_cast<LPARAM>(w));
    if (!dlg) {
        // WM_NCDESTROY may have deleted it already (creation failed late).
        if (g_window == w) {
            g_window = nullptr;
            delete w;
        }
        error_box(owner, format("Cannot open the output tray (error %lu).", (unsigned long)GetLastError()));
        return;
    }
    place_beside(dlg, owner);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(GetDlgItem(dlg, IDC_TRAY_LIST));
}

bool output_tray_message(MSG& msg) {
    if (!g_window) return false;
    HWND dlg = g_window->dlg();
    return dlg && IsWindow(dlg) && IsDialogMessageW(dlg, &msg);
}

} // namespace win32
} // namespace em34xx
