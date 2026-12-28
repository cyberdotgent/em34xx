// SPDX-License-Identifier: GPL-3.0-or-later
#include "config/profile.hpp"

#include "config/settings.hpp"
#include "models/model.hpp"
#include "util/fingerprint.hpp"
#include "util/strings.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace em34xx {

const char* profile_tls_mode_name(ProfileTlsMode m) {
    switch (m) {
    case ProfileTlsMode::System: return "system";
    case ProfileTlsMode::AcceptAll: return "none";
    case ProfileTlsMode::Fingerprint: return "fingerprint";
    }
    return "?";
}

bool parse_profile_tls_mode(const std::string& text, ProfileTlsMode& out) {
    const std::string t = to_lower(trim(text));
    if (t == "system" || t == "on" || t == "verify") out = ProfileTlsMode::System;
    else if (t == "none" || t == "off" || t == "insecure" || t == "accept-all") out = ProfileTlsMode::AcceptAll;
    else if (t == "fingerprint" || t == "sha256" || t == "pin") out = ProfileTlsMode::Fingerprint;
    else return false;
    return true;
}

const ProfileSession& Profile::session(size_t i) const {
    static const ProfileSession unused;
    return i < sessions.size() ? sessions[i] : unused;
}

ProfileSession& Profile::session(size_t i) {
    if (i >= sessions.size()) sessions.resize(i + 1);
    return sessions[i];
}

size_t Profile::session_slots() const {
    const Model* m = find_model(model);
    size_t n = m ? m->info().sessions.size() : 1;
    for (size_t i = 0; i < sessions.size(); ++i)
        if (sessions[i].used()) n = std::max(n, i + 1);
    return std::max<size_t>(n, 1);
}

SessionKind Profile::session_kind(size_t i) const {
    const Model* m = find_model(model);
    return m && i < m->info().sessions.size() ? m->info().sessions[i] : SessionKind::Display;
}

LineKind Profile::line() const {
    const Model* m = find_model(model);
    return m ? m->info().line : LineKind::Twinax;
}

const Attachment* Profile::session_attachment(size_t i) const {
    const std::string& id = session(i).protocol;
    return id.empty() ? &default_attachment(line()) : find_attachment(id);
}

void Profile::set_attachment(const Attachment& a) {
    const Attachment* before = attachment();
    if (before && before != &a) {
        // The conventional port of the kind left behind, with TLS or
        // without, becomes the new one's.
        ProfileSession& s1 = session(0);
        if (s1.port == before->port || s1.port == before->tls_port)
            s1.port = s1.tls && a.uses(kFieldTls) ? a.tls_port : a.port;
    }
    // The cable's printer settings are kept with its one connection, a
    // session's with the session that can print.
    if (before && before->scope != a.scope) {
        ProfilePrinter kept;
        if (a.scope == AttachmentScope::Cable) kept = printer_for("");
        else std::swap(kept, session(0).printer);
        size_t to = 0;
        if (a.scope == AttachmentScope::Session)
            for (size_t i = session_slots(); i-- > 0;)
                if (session_kind(i) != SessionKind::Display) to = i;
        session(to).printer = kept;
    }
    for (size_t i = 0; i < sessions.size(); ++i) {
        ProfileSession& s = sessions[i];
        s.protocol = a.id;
        if (!a.uses(kFieldTls)) s.tls = false;
        if (a.scope == AttachmentScope::Cable && i > 0) s.host.clear();
    }
}

void Profile::fit_attachment() {
    const Attachment* a = attachment();
    if (!a || !a->in_profiles || a->line != line()) set_attachment(default_attachment(line()));
    else if (whole_cable()) set_attachment(*a);   // no other session is used
}

bool Profile::whole_cable() const {
    const Attachment* a = attachment();
    return a && a->scope == AttachmentScope::Cable;
}

bool Profile::can_print(size_t i) const {
    if (!whole_cable()) return session_kind(i) != SessionKind::Display;
    for (size_t k = 0; k < session_slots(); ++k)
        if (session_kind(k) != SessionKind::Display) return true;
    return false;
}

bool Profile::any_tls() const {
    for (const ProfileSession& s : sessions)
        if (s.used() && s.tls) return true;
    return false;
}

std::string Profile::validate() const {
    if (trim(model).empty()) return "no terminal type";
    // A 3270 (coax) terminal has one session, and its device name is a
    // TN3270E LU name of at most 8 characters [documented: SNA LU names].
    const Model* m = find_model(model);
    const bool coax = m && m->info().line == LineKind::Coax;
    if (m) {
        const std::string pointer = pointing_device_error(m->info(), pointing_device);
        if (!pointer.empty()) return pointer;
    }
    if (sessions.empty() || !sessions[0].used())
        return whole_cable() ? std::string(attachment()->label) + " needs a host name" : "session 1 needs a host name";
    // One protocol for every used session; a kind for the whole cable is
    // session 1's alone.
    const Attachment* kind = attachment();
    if (!kind || !kind->in_profiles) return format("session 1: unknown protocol '%s'", sessions[0].protocol.c_str());
    if (kind->line != line())
        return format("session 1: %s is not for %s terminals", kind->label, line_kind_name(line()));
    for (size_t i = 1; i < sessions.size(); ++i) {
        if (!sessions[i].used()) continue;
        const Attachment* other = session_attachment(i);
        if (kind->scope == AttachmentScope::Cable)
            return format("%s carries the whole cable over session 1's connection: clear session %zu", kind->label,
                          i + 1);
        if (other != kind)
            return format("session %zu: every session uses the same protocol (%s, as session 1)", i + 1, kind->label);
    }
    if (sessions.size() > kMaxSessions) return format("at most %zu sessions", kMaxSessions);
    if (m)
        for (size_t i = m->info().sessions.size(); i < sessions.size(); ++i)
            if (sessions[i].used()) {
                const size_t n = m->info().sessions.size();
                return format("the IBM %s has %s: clear session %zu", m->info().name.c_str(),
                              n == 1 ? "one session" : format("%zu sessions", n).c_str(), i + 1);
            }
    for (size_t i = 0; i < sessions.size(); ++i) {
        const ProfileSession& s = sessions[i];
        const std::string which = whole_cable() ? std::string(kind->label) : format("session %zu", i + 1);
        if (coax && s.device_name.size() > 8) return which + ": an LU name has at most 8 characters";
        if (!s.used()) {
            if (i == 0) return "session 1 needs a host name";
            continue;
        }
        if (s.host.find_first_of(" \t\r\n") != std::string::npos) return which + ": the host name contains blanks";
        if (s.port == 0) return which + ": the port must be 1..65535";
        if (s.tls && !kind->uses(kFieldTls)) return which + format(": %s has no TLS", kind->label);
        if (s.device_name.size() > 10) return which + ": the device name is longer than 10 characters";
        Sha256Digest d;
        if (!s.cert_sha256.empty() && !parse_sha256_fingerprint(s.cert_sha256, d))
            return which + ": the certificate fingerprint is not a SHA-256 fingerprint";
        const ProfilePrinter& pr = s.printer;
        if (!pr.paper.empty() && pr.paper != "plain" && pr.paper != "green" && pr.paper != "blue")
            return which + ": the paper is not plain, green or blue";
        for (const std::string* f : {&pr.courier, &pr.line_printer, &pr.cg_times, &pr.univers})
            if (f->size() > 100 || f->find_first_of("\r\n\t") != std::string::npos)
                return which + ": a printer font name is not a font family name";
    }
    Sha256Digest d;
    if (any_tls() && tls_mode == ProfileTlsMode::Fingerprint) {
        if (trim(tls_cert_sha256).empty()) return "TLS: the certificate fingerprint is empty";
        if (!parse_sha256_fingerprint(tls_cert_sha256, d))
            return "TLS: the certificate fingerprint is not a SHA-256 fingerprint (32 hex bytes)";
    }
    if (!tls_min_version.empty()) {
        TlsVersion v;
        if (!parse_tls_version(tls_min_version, v) || v == TlsVersion::Any)
            return "TLS: the minimum version must be ssl3, 1.0, 1.1, 1.2 or 1.3";
    }
    return {};
}

void Profile::normalize() {
    const Model* m = nullptr;
    const ModelVariant* v = nullptr;
    if (!find_model_variant(model, m, v) || !v) return;
    model = m->info().name;   // also for "3477-FG" in `model`
    if (!variant.empty())
        if (const ModelVariant* named = m->find_variant(variant)) v = named;
    variant = v->id;
    const Phosphor* p = v->phosphor(phosphor);
    phosphor = p ? p->id : std::string();
}

bool Profile::operator==(const Profile& other) const {
    Profile mine = *this, theirs = other;
    mine.normalize();
    theirs.normalize();
    const Profile& o = other;
    if (mine.model != theirs.model || mine.variant != theirs.variant || mine.phosphor != theirs.phosphor ||
        crt != o.crt || pointing_device != o.pointing_device || tls_mode != o.tls_mode ||
        tls_cert_sha256 != o.tls_cert_sha256 || tls_min_version != o.tls_min_version)
        return false;
    for (size_t i = 0; i < std::max(sessions.size(), o.sessions.size()); ++i) {
        const ProfileSession &a = session(i), &b = o.session(i);
        if (a.host != b.host || a.port != b.port || a.tls != b.tls || a.device_name != b.device_name ||
            a.cert_sha256 != b.cert_sha256 || a.printer != b.printer ||
            session_attachment(i) != o.session_attachment(i))
            return false;
    }
    return true;
}

const ProfilePrinter& Profile::printer_for(const std::string& source) const {
    static const ProfilePrinter kDefault;
    unsigned n = 0;
    char tail = 0;
    if (std::sscanf(source.c_str(), "Session %u%c", &n, &tail) == 1 && n >= 1 && n <= sessions.size())
        return sessions[n - 1].printer;
    for (const ProfileSession& s : sessions)
        if (!s.printer.is_default()) return s.printer;
    return kDefault;
}

bool parse_profile(const std::string& text, const std::string& origin, Profile& out, std::string& error) {
    toml::table root;
    try {
        root = toml::parse(text, origin);
    } catch (const toml::parse_error& e) {
        std::ostringstream os;
        os << origin << ": " << e.description() << " (line " << e.source().begin.line << ")";
        error = os.str();
        return false;
    }
    Profile p;
    if (auto f = root["format"].value<int64_t>()) {
        if (*f > Profile::kFormat) {
            error = origin + ": written by a newer em34xx (profile format " + std::to_string(*f) + ")";
            return false;
        }
    }
    const Model* model = nullptr;
    const ModelVariant* variant = nullptr;
    bool variant_named = false;
    if (auto v = root["model"].value<std::string>()) {
        p.model = *v;
        if (find_model_variant(*v, model, variant) && variant) {
            variant_named = to_lower(*v).find(to_lower(variant->id)) != std::string::npos;
            p.model = model->info().name;
            p.variant = variant->id;
        }
    }
    if (const toml::table* t = root["display"].as_table()) {
        if (auto v = (*t)["phosphor"].value<std::string>()) p.phosphor = *v;
        if (auto v = (*t)["subtype"].value<std::string>()) {
            // Formats 1 and 2.
            DisplaySubtype legacy;
            if (!parse_display_subtype(*v, legacy)) {
                error = origin + ": display.subtype must be \"green\", \"amber\", \"paperwhite\" or \"color\"";
                return false;
            }
            if (model && variant) {
                std::string legacy_variant, legacy_phosphor;
                select_legacy_display(*model, legacy, legacy_variant, legacy_phosphor);
                if (!variant_named) p.variant = legacy_variant;
                if (p.phosphor.empty()) p.phosphor = legacy_phosphor;
            }
        }
        if (auto v = (*t)["crt"].value<bool>()) p.crt = *v;
    }
    if (auto v = root["pointing_device"].value<std::string>()) p.pointing_device = *v == "none" ? "" : trim(*v);
    bool tls_default = false;   // format 1: one switch for every session
    if (const toml::table* t = root["tls"].as_table()) {
        if (auto v = (*t)["enabled"].value<bool>()) tls_default = *v;
        if (auto v = (*t)["verify"].value<std::string>()) {
            if (!parse_profile_tls_mode(*v, p.tls_mode)) {
                error = origin + ": tls.verify must be \"system\", \"none\" or \"fingerprint\"";
                return false;
            }
        }
        if (auto v = (*t)["cert_sha256"].value<std::string>()) p.tls_cert_sha256 = *v;
        if (auto v = (*t)["min_version"].value<std::string>()) p.tls_min_version = *v;
    }
    if (const toml::node* n = root.get("session")) {
        const toml::array* arr = n->as_array();
        if (!arr) {
            error = origin + ": session must be an array of tables ([[session]])";
            return false;
        }
        if (arr->size() > Profile::kMaxSessions) {
            error = origin + format(": at most %zu sessions", Profile::kMaxSessions);
            return false;
        }
        size_t i = 0;
        for (const toml::node& node : *arr) {
            const toml::table* t = node.as_table();
            if (!t) {
                error = origin + ": [[session]] entries must be tables";
                return false;
            }
            ProfileSession& s = p.session(i++);
            s.tls = tls_default;
            if (auto v = (*t)["protocol"].value<std::string>()) s.protocol = to_lower(trim(*v));
            if (auto v = (*t)["host"].value<std::string>()) s.host = trim(*v);
            if (auto v = (*t)["tls"].value<bool>()) s.tls = *v;
            if (auto v = (*t)["port"].value<int64_t>()) {
                if (*v <= 0 || *v > 65535) {
                    error = origin + ": session port out of range";
                    return false;
                }
                s.port = uint16_t(*v);
            }
            if (auto v = (*t)["device_name"].value<std::string>()) s.device_name = *v;
            if (auto v = (*t)["cert_sha256"].value<std::string>()) s.cert_sha256 = *v;
            if (const toml::table* pr = (*t)["printer"].as_table()) {
                if (auto v = (*pr)["paper"].value<std::string>()) s.printer.paper = trim(*v);
                if (auto v = (*pr)["courier"].value<std::string>()) s.printer.courier = trim(*v);
                if (auto v = (*pr)["line_printer"].value<std::string>()) s.printer.line_printer = trim(*v);
                if (auto v = (*pr)["cg_times"].value<std::string>()) s.printer.cg_times = trim(*v);
                if (auto v = (*pr)["univers"].value<std::string>()) s.printer.univers = trim(*v);
            }
        }
    }
    p.normalize();
    out = p;
    return true;
}

std::string profile_to_toml(const Profile& profile) {
    Profile p = profile;
    p.normalize();   // the file names the variant and the phosphor
    toml::table display{{"crt", p.crt}};
    if (!p.phosphor.empty()) display.insert("phosphor", p.phosphor);
    toml::table tls{{"verify", profile_tls_mode_name(p.tls_mode)}};
    if (!p.tls_cert_sha256.empty()) tls.insert("cert_sha256", p.tls_cert_sha256);
    if (!p.tls_min_version.empty()) tls.insert("min_version", p.tls_min_version);
    // Session N is the Nth entry: an unused one before a used one stays.
    size_t count = 1;
    for (size_t i = 0; i < p.sessions.size(); ++i)
        if (p.sessions[i].used()) count = i + 1;
    toml::array sessions;
    bool other_protocol = false;   // one an older em34xx would take for the default
    for (size_t i = 0; i < count; ++i) {
        const ProfileSession& s = p.session(i);
        if (i > 0 && !s.used()) {
            sessions.push_back(toml::table{{"host", ""}});
            continue;
        }
        toml::table t{{"host", s.host}, {"port", int64_t(s.port)}, {"tls", s.tls}};
        if (!s.protocol.empty()) {
            t.insert("protocol", s.protocol);
            other_protocol = other_protocol || p.session_attachment(i) != &default_attachment(p.line());
        }
        if (!s.device_name.empty()) t.insert("device_name", s.device_name);
        if (!s.cert_sha256.empty()) t.insert("cert_sha256", s.cert_sha256);
        if (!s.printer.is_default()) {
            toml::table pr{{"paper", s.printer.paper.empty() ? std::string("plain") : s.printer.paper}};
            if (!s.printer.courier.empty()) pr.insert("courier", s.printer.courier);
            if (!s.printer.line_printer.empty()) pr.insert("line_printer", s.printer.line_printer);
            if (!s.printer.cg_times.empty()) pr.insert("cg_times", s.printer.cg_times);
            if (!s.printer.univers.empty()) pr.insert("univers", s.printer.univers);
            t.insert("printer", std::move(pr));
        }
        sessions.push_back(std::move(t));
    }
    toml::table root{{"format", int64_t(other_protocol ? Profile::kFormat : 3)},
                     {"model", p.variant.empty() ? p.model : p.variant},
                     {"display", display},
                     {"tls", tls},
                     {"session", sessions}};
    if (!p.pointing_device.empty()) root.insert("pointing_device", p.pointing_device);
    std::ostringstream os;
    os << "# em34xx connection profile (docs/frontend-win32.md). Passwords are never stored.\n\n" << root << "\n";
    return os.str();
}

bool load_profile(const std::string& path, Profile& out, std::string& error) {
    std::string text;
    if (!read_text_file(path, text, error)) return false;
    return parse_profile(text, path, out, error);
}

bool save_profile(const std::string& path, const Profile& p, std::string& error) {
    return write_text_file(path, profile_to_toml(p), error);
}

bool profile_connect_config(const Profile& p, const AppConfig& base, TlsVersion default_tls_min, AppConfig& out,
                            std::string& error) {
    error = p.validate();
    if (!error.empty()) return false;
    out = base;
    const ProfileSession& s1 = p.session(0);
    const Attachment& kind = *p.attachment();   // validate() checked it
    out.attachment = kind.id;
    if (kind.scope == AttachmentScope::Cable) {
        // The controller at the other end drives every station address.
        out.twinax.remote_host = s1.host;
        out.twinax.remote_port = s1.port;
        return true;
    }
    out.twinax.stations.clear();
    TelnetConfig& tn = out.tn5250;
    tn.host = s1.host;
    tn.port = s1.port;
    tn.device_name = to_upper(s1.device_name);   // DEVNAME / LU names are upper case
    // [tn5250] is session 1; session 2 overrides what differs (StationConfig).
    tn.tls = s1.tls;
    tn.tls_verify = p.tls_mode == ProfileTlsMode::AcceptAll ? TlsVerify::None : TlsVerify::System;
    const std::string pin = p.tls_mode == ProfileTlsMode::Fingerprint ? p.tls_cert_sha256 : std::string();
    tn.tls_cert_sha256 = s1.tls ? pin : std::string();
    tn.tls_min_version = default_tls_min;
    if (!p.tls_min_version.empty()) parse_tls_version(p.tls_min_version, tn.tls_min_version);
    if (tn.tls_max_version != TlsVersion::Any && tn.tls_max_version < tn.tls_min_version)
        tn.tls_max_version = TlsVersion::Any;
    if (!tn.tls) tn.ca_file.clear();

    // Session N is station address N - 1. What a session that can be
    // either turns out to be, the terminal says (StationType::Auto).
    auto station_type = [&](size_t i) {
        switch (p.session_kind(i)) {
        case SessionKind::Display: return StationType::Display;
        case SessionKind::Printer: return StationType::Printer;
        case SessionKind::DisplayOrPrinter: return StationType::Auto;
        }
        return StationType::Display;
    };
    StationConfig st0{0, station_type(0), "", ""};
    if (st0.type != StationType::Printer && s1.tls && !s1.cert_sha256.empty()) st0.tls_cert_sha256 = s1.cert_sha256;
    out.twinax.stations.push_back(st0);
    for (size_t i = 1; i < p.sessions.size(); ++i) {
        const ProfileSession& s = p.sessions[i];
        if (!s.used()) continue;
        StationConfig st{unsigned(i), station_type(i), to_upper(s.device_name), ""};
        if (st.type != StationType::Printer) {   // a printer session has no host session yet
            if (s.host != s1.host) st.host = s.host;
            if (s.port != s1.port) st.port = s.port;
            st.tls = s.tls ? 1 : 0;
            if (s.tls) {
                if (!s.cert_sha256.empty()) st.tls_cert_sha256 = s.cert_sha256;
                else if (!s1.tls) st.tls_cert_sha256 = pin;   // [tn5250] is plain: the profile's pin goes here
            }
        }
        out.twinax.stations.push_back(st);
    }
    error = out.tn5250.validate();
    if (error.empty()) error = out.twinax.validate();
    return error.empty();
}

void profile_trust_certificate(Profile& p, unsigned station, const Sha256Digest& sha256) {
    const std::string fp = format_sha256_fingerprint(sha256);
    const ProfileSession& s1 = p.session(0);
    if (station < p.sessions.size() && station > 0) {
        ProfileSession& s = p.sessions[station];
        if (s.host != s1.host || s.port != s1.port) {
            s.cert_sha256 = fp;
            return;
        }
    }
    p.tls_mode = ProfileTlsMode::Fingerprint;
    p.tls_cert_sha256 = fp;
    p.sessions[0].cert_sha256.clear();
}

} // namespace em34xx
