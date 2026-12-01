// SPDX-License-Identifier: GPL-3.0-or-later
#include "tray/output_tray.hpp"

#include "util/file_io.hpp"
#include "util/log.hpp"
#include "util/strings.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>

namespace fs = std::filesystem;

namespace em34xx {

namespace {

constexpr const char* kOutput = "output.prn";
constexpr const char* kMeta = "job.toml";

std::string utf8(const fs::path& p) {
#if defined(__cpp_char8_t)
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
#else
    return p.u8string();
#endif
}

std::string id_for(int64_t created, unsigned n) {
    const std::time_t t = static_cast<std::time_t>(created);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", &tm);
    return format("%s-%03u", buf, n);
}

bool parse_meta(const std::string& path, const std::string& id, TrayJob& job, std::string& error) {
    toml::table t;
    try {
        t = toml::parse_file(path);
    } catch (const toml::parse_error& e) {
        error = std::string(e.description());
        return false;
    }
    if (t["format"].value_or<int64_t>(0) != 1) {
        error = "unknown format";
        return false;
    }
    job.id = id;
    job.created = t["created"].value_or<int64_t>(0);
    job.source = t["source"].value_or<std::string>("");
    job.title = t["title"].value_or<std::string>("");
    job.pages = static_cast<unsigned>(std::max<int64_t>(0, t["pages"].value_or<int64_t>(0)));
    job.setup_bytes = static_cast<uint64_t>(std::max<int64_t>(0, t["setup_bytes"].value_or<int64_t>(0)));
    job.unread = t["unread"].value_or(true);
    return true;
}

bool newer(const TrayJob& a, const TrayJob& b) { return a.id > b.id; }

} // namespace

std::string output_tray_dir(const std::string& user_root, const std::string& profile) {
    fs::path p = path_from_utf8(user_root) / "output";
    p = profile.empty() ? p / "unsaved" : p / "profiles" / path_from_utf8(profile);
    return utf8(p);
}

OutputTray::OutputTray(std::string dir) : dir_(std::move(dir)) {}

std::string OutputTray::job_dir(const std::string& id) const { return utf8(path_from_utf8(dir_) / id); }

std::string OutputTray::output_path(const std::string& id) const {
    return utf8(path_from_utf8(dir_) / id / kOutput);
}

bool OutputTray::open(std::string& error) {
    std::error_code ec;
    fs::create_directories(path_from_utf8(dir_), ec);
    if (ec) {
        error = "cannot create the output tray " + dir_ + ": " + ec.message();
        return false;
    }
    reload();
    return true;
}

void OutputTray::reload() {
    std::vector<TrayJob> jobs;
    std::error_code ec;
    for (fs::directory_iterator it(path_from_utf8(dir_), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        const std::string id = utf8(it->path().filename());
        const fs::path meta = it->path() / kMeta;
        if (!fs::exists(meta, ec)) continue;   // a job still being written, or not ours
        TrayJob job;
        std::string why;
        if (!parse_meta(utf8(meta), id, job, why)) {
            LOG_WARN("tray", "%s: skipped (%s)", utf8(meta).c_str(), why.c_str());
            continue;
        }
        uint64_t size = 0;
        if (!file_size(utf8(it->path() / kOutput), size)) {
            LOG_WARN("tray", "%s: no %s, skipped", utf8(it->path()).c_str(), kOutput);
            continue;
        }
        job.bytes = size >= job.setup_bytes ? size - job.setup_bytes : 0;
        jobs.push_back(std::move(job));
    }
    std::sort(jobs.begin(), jobs.end(), newer);
    std::lock_guard<std::mutex> g(mu_);
    jobs_ = std::move(jobs);
    bump();
}

std::vector<TrayJob> OutputTray::jobs() const {
    std::lock_guard<std::mutex> g(mu_);
    return jobs_;
}

bool OutputTray::find(const std::string& id, TrayJob& out) const {
    std::lock_guard<std::mutex> g(mu_);
    for (const TrayJob& j : jobs_)
        if (j.id == id) {
            out = j;
            return true;
        }
    return false;
}

size_t OutputTray::unread_count() const {
    std::lock_guard<std::mutex> g(mu_);
    return size_t(std::count_if(jobs_.begin(), jobs_.end(), [](const TrayJob& j) { return j.unread; }));
}

bool OutputTray::write_meta(const TrayJob& job, std::string& error) const {
    toml::table t;
    t.insert("format", 1);
    t.insert("created", job.created);
    t.insert("source", job.source);
    t.insert("title", job.title);
    t.insert("pages", int64_t(job.pages));
    t.insert("setup_bytes", int64_t(job.setup_bytes));
    t.insert("unread", job.unread);
    std::ostringstream out;
    out << t << "\n";
    const std::string s = out.str();
    return write_file_atomic(utf8(path_from_utf8(job_dir(job.id)) / kMeta), reinterpret_cast<const uint8_t*>(s.data()),
                             s.size(), error);
}

bool OutputTray::add(const TrayJobData& data, std::string& id, std::string& error) {
    TrayJob job;
    job.created = data.created ? data.created : int64_t(std::time(nullptr));
    job.source = data.source;
    job.title = data.title;
    job.pages = data.pages;
    job.bytes = data.data.size();
    job.setup_bytes = data.setup.size();
    job.unread = true;

    std::lock_guard<std::mutex> g(mu_);
    std::error_code ec;
    // The first free id for this second (also against folders not listed).
    for (unsigned n = 1;; ++n) {
        job.id = id_for(job.created, n);
        if (std::none_of(jobs_.begin(), jobs_.end(), [&](const TrayJob& j) { return j.id == job.id; }) &&
            !fs::exists(path_from_utf8(job_dir(job.id)), ec))
            break;
        if (n == 999) {
            error = "too many jobs in one second";
            return false;
        }
    }
    const fs::path dir = path_from_utf8(job_dir(job.id));
    fs::create_directories(dir, ec);
    if (ec) {
        error = "cannot create " + utf8(dir) + ": " + ec.message();
        return false;
    }
    std::vector<uint8_t> bytes;
    bytes.reserve(data.setup.size() + data.data.size());
    bytes.insert(bytes.end(), data.setup.begin(), data.setup.end());
    bytes.insert(bytes.end(), data.data.begin(), data.data.end());
    // The output first, job.toml last: a folder without job.toml is not a job.
    if (!write_file_atomic(utf8(dir / kOutput), bytes.data(), bytes.size(), error) || !write_meta(job, error)) {
        fs::remove_all(dir, ec);
        return false;
    }
    id = job.id;
    jobs_.insert(std::upper_bound(jobs_.begin(), jobs_.end(), job, newer), job);
    bump();
    return true;
}

bool OutputTray::read_output(const std::string& id, std::vector<uint8_t>& bytes, uint64_t& setup_bytes,
                             std::string& error) const {
    TrayJob job;
    if (!find(id, job)) {
        error = "no job " + id + " in the output tray";
        return false;
    }
    std::ifstream in(path_from_utf8(output_path(id)), std::ios::binary);
    if (!in) {
        error = "cannot read " + output_path(id);
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    setup_bytes = std::min<uint64_t>(job.setup_bytes, bytes.size());
    return true;
}

bool OutputTray::read_job_bytes(const std::string& id, std::vector<uint8_t>& bytes, std::string& error) const {
    uint64_t setup = 0;
    if (!read_output(id, bytes, setup, error)) return false;
    bytes.erase(bytes.begin(), bytes.begin() + long(setup));
    return true;
}

bool OutputTray::set_unread(const std::vector<std::string>& ids, bool unread, std::string& error) {
    const std::set<std::string> want(ids.begin(), ids.end());
    std::lock_guard<std::mutex> g(mu_);
    bool ok = true;
    for (TrayJob& j : jobs_) {
        if (!want.count(j.id) || j.unread == unread) continue;
        TrayJob changed = j;
        changed.unread = unread;
        if (!write_meta(changed, error)) {
            ok = false;
            continue;
        }
        j.unread = unread;
    }
    bump();
    return ok;
}

bool OutputTray::remove(const std::vector<std::string>& ids, std::string& error) {
    const std::set<std::string> want(ids.begin(), ids.end());
    std::lock_guard<std::mutex> g(mu_);
    bool ok = true;
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        if (!want.count(it->id)) {
            ++it;
            continue;
        }
        std::error_code ec;
        fs::remove_all(path_from_utf8(job_dir(it->id)), ec);
        if (ec) {
            error = "cannot delete " + job_dir(it->id) + ": " + ec.message();
            ok = false;
            ++it;
            continue;
        }
        it = jobs_.erase(it);
    }
    bump();
    return ok;
}

bool OutputTray::clear(std::string& error) {
    std::vector<std::string> ids;
    for (const TrayJob& j : jobs()) ids.push_back(j.id);
    return remove(ids, error);
}

bool OutputTray::move_all_to(OutputTray& dest, std::string& error) {
    if (&dest == this || dest.dir_ == dir_) return true;
    std::scoped_lock g(mu_, dest.mu_);
    bool ok = true;
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        TrayJob job = *it;
        std::error_code ec;
        for (unsigned n = 1; n < 1000; ++n) {
            if (std::none_of(dest.jobs_.begin(), dest.jobs_.end(), [&](const TrayJob& j) { return j.id == job.id; }) &&
                !fs::exists(path_from_utf8(dest.job_dir(job.id)), ec))
                break;
            job.id = id_for(job.created, n + 1);
        }
        fs::create_directories(path_from_utf8(dest.dir_), ec);
        fs::rename(path_from_utf8(job_dir(it->id)), path_from_utf8(dest.job_dir(job.id)), ec);
        if (ec) {
            error = "cannot move " + job_dir(it->id) + ": " + ec.message();
            ok = false;
            ++it;
            continue;
        }
        dest.jobs_.insert(std::upper_bound(dest.jobs_.begin(), dest.jobs_.end(), job, newer), job);
        it = jobs_.erase(it);
    }
    bump();
    dest.bump();
    return ok;
}

} // namespace em34xx
