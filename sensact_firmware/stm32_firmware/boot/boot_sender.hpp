// Sendeseite des Firmware-Updates der sensactUp-Stationen (STM32F103) ueber CAN: ein nicht
// blockierender Automat, der ein Paket (build/<preset>/sensact_f103.bin) an den Bootloader einer
// Station uebertraegt - derselbe Ablauf wie tools/sensact_f103_flash.py (catch_bootloader, transfer,
// start), Protokoll in boot_protocol.hpp.
//
// Ohne Hardware, ohne Heap, ohne Uhr: der Aufrufer (ESP32-Gateway main/node_canflasher.hh, Host-Test
// host_test/test_boot_sender.cpp) gibt die Zeit in ms mit, reicht empfangene Frames an on_frame()
// und ruft poll() regelmaessig auf. Gesendet wird ueber ein Callback; liefert es false (TX-Puffer
// voll), versucht der Automat denselben Frame beim naechsten poll() erneut.
//
//   Sender s(send_fn, ctx);
//   if (!s.start(image, size, /*station*/ -1, /*force*/ false, now)) puts(s.error());
//   while (s.busy()) { ... s.on_frame(f, now) ... s.poll(now); }
//
// Ablauf: START_IAP an die Knoten-App der Station (altes CAN-ID-Schema, nicht bei Station 255) ->
// auf HELLO warten (sonst QUERY) -> sofort QUERY (haelt den Bootloader 10 s fest) -> Protokoll
// pruefen -> hat die Station schon dieses Paket (gleiche CRC, gueltig) und nicht force: nur START ->
// sonst BEGIN, DATA in Fenstern zu window_frames Frames, END, START.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>

#include "boot_protocol.hpp"

namespace sensact::boot {

/// Kommando START_IAP an eine App (eCommandType); im alten CAN-ID-Schema ist die ID die App-Nummer.
inline constexpr std::uint8_t app_cmd_start_iap = 1;

/// Zeiten wie im Python-Werkzeug.
struct SenderTiming {
    std::uint32_t wait_hello_ms = 15'000;  ///< Warten auf HELLO nach START_IAP (oder Aus-/Einschalten)
    std::uint32_t query_ms = 500;
    std::uint32_t begin_ms = 15'000;       ///< Loeschen dauert bis ~4 s
    std::uint32_t ack_ms = 500;            ///< Antwort auf ein DATA-Fenster
    std::uint32_t retries = 10;            ///< Wiederholungen eines Fensters ohne Antwort
    std::uint32_t end_ms = 3'000;
    std::uint32_t start_ms = 1'000;
};

enum class SendState : std::uint8_t {
    Idle,       ///< noch nichts gestartet
    WaitHello,  ///< START_IAP gesendet, warte auf HELLO
    Probe,      ///< kein HELLO: QUERY, vielleicht wartet der Bootloader schon
    Hold,       ///< QUERY zum Festhalten
    Begin,      ///< BEGIN gesendet (Loeschen)
    Data,       ///< DATA-Fenster
    End,        ///< END gesendet (CRC-Pruefung)
    Start,      ///< START gesendet
    Done,       ///< Firmware laeuft (uebertragen oder schon aktuell)
    Failed,     ///< error() sagt warum
};

[[nodiscard]] constexpr const char* state_name(SendState s) noexcept {
    switch (s) {
        case SendState::Idle: return "IDLE";
        case SendState::WaitHello: return "WAIT_HELLO";
        case SendState::Probe: return "PROBE";
        case SendState::Hold: return "HOLD";
        case SendState::Begin: return "BEGIN";
        case SendState::Data: return "DATA";
        case SendState::End: return "END";
        case SendState::Start: return "START";
        case SendState::Done: return "DONE";
        case SendState::Failed: return "FAILED";
    }
    return "?";
}

/// Status-Namen der Bootloader-Antworten (boot_protocol.hpp, Status), wie im Python-Werkzeug.
[[nodiscard]] constexpr const char* status_name(std::uint8_t s) noexcept {
    constexpr const char* names[] = {"OK",         "BAD_STATE",  "BAD_SIZE", "WRONG_NODE", "FLASH_ERROR",
                                     "BAD_LENGTH", "BAD_CRC",    "BAD_IMAGE", "NO_APP"};
    return s < sizeof names / sizeof names[0] ? names[s] : "?";
}

/// Kurzer Text ohne <cstdio>: fuer Fehlermeldungen.
class SenderText {
public:
    SenderText& clear() noexcept {
        n_ = 0;
        buf_[0] = '\0';
        return *this;
    }
    SenderText& add(const char* s) noexcept {
        while (*s != '\0' && n_ + 1 < buf_.size()) buf_[n_++] = *s++;
        buf_[n_] = '\0';
        return *this;
    }
    SenderText& num(std::uint32_t v) noexcept {
        char tmp[11];
        int i = 0;
        do {
            tmp[i++] = static_cast<char>('0' + v % 10);
            v /= 10;
        } while (v != 0);
        while (i > 0 && n_ + 1 < buf_.size()) buf_[n_++] = tmp[--i];
        buf_[n_] = '\0';
        return *this;
    }
    SenderText& hex8(std::uint32_t v) noexcept {
        for (int k = 7; k >= 0 && n_ + 1 < buf_.size(); --k) buf_[n_++] = "0123456789ABCDEF"[(v >> (4 * k)) & 0xFu];
        buf_[n_] = '\0';
        return *this;
    }
    [[nodiscard]] const char* c_str() const noexcept { return buf_.data(); }
    [[nodiscard]] bool empty() const noexcept { return n_ == 0; }

private:
    std::array<char, 112> buf_{};
    std::size_t n_ = 0;
};

class Sender {
public:
    /// Einen Frame senden; false = jetzt nicht moeglich (TX voll), beim naechsten poll() erneut.
    using SendFn = bool (*)(void* ctx, const Frame& frame);

    Sender(SendFn send, void* ctx, SenderTiming timing = {}) noexcept : send_(send), ctx_(ctx), t_(timing) {}

    /// Prueft ein Paket wie check() im Python-Werkzeug (Kopf, Board, Laenge == Dateigroesse, CRC).
    /// Ok: `header` ist der Kopf; sonst steht der Grund in `why`.
    static bool check(const std::uint8_t* image, std::uint32_t size, AppHeader& header, SenderText& why) noexcept {
        why.clear();
        header = AppHeader{};
        if (image == nullptr || size < app_header_offset + sizeof(AppHeader)) {
            why.add("Datei zu kurz fuer einen Image-Kopf");
            return false;
        }
        const std::uint32_t at = find_header(image, size);
        if (at == 0) {
            why.add("kein sensact-Stationspaket (Image-Kopf fehlt)");
            return false;
        }
        std::memcpy(&header, image + at, sizeof header);
        header.name[sizeof header.name - 1] = '\0';
        if (header.version != header_version) {
            why.add("Image-Kopf Version ").num(header.version).add(", erwartet ").num(header_version);
            return false;
        }
        const Layout* layout = layout_of(header.board);
        if (layout == nullptr) {
            why.add("Paket fuer Board ").num(header.board).add(", bekannt sind sensactUp rev 0.2 (")
                .num(board_sensactup02).add(") und sensactHS08 (").num(board_sensacths08).add(")");
            return false;
        }
        if (layout->header_offset != at) {
            why.add("Image-Kopf bei +").num(at).add(", Board ").num(header.board).add(" hat ihn bei +")
                .num(layout->header_offset);
            return false;
        }
        if (header.image_size != size || size > layout->app_max_size()) {
            why.add("Laenge im Kopf ").num(header.image_size).add(", Datei ").num(size).add(" (hoechstens ")
                .num(layout->app_max_size()).add(") - Paket nicht versiegelt?");
            return false;
        }
        AppHeader h{};
        switch (check_image(image, h, *layout)) {  // liest genau header.image_size == size Byte
            case ImageStatus::Ok: return true;
            case ImageStatus::BadCrc: why.add("CRC des Pakets falsch - Paket beschaedigt oder nicht versiegelt"); return false;
            case ImageStatus::BadVectors: why.add("Vektortabelle des Pakets ungueltig (Stack/Reset-Vektor)"); return false;
            default: why.add("Image-Kopf des Pakets ungueltig"); return false;
        }
    }

    /// Uebertragung beginnen. station: Station am Bus (0..255), -1 = die des Pakets. reboot: vorher
    /// START_IAP an die Knoten-App (sonst muss die Station von Hand neu gestartet werden).
    /// false: Paket ungueltig oder schon eine Uebertragung im Gange (error()).
    bool start(const std::uint8_t* image, std::uint32_t size, int station, bool force, std::uint32_t now_ms,
               bool reboot = true) noexcept {
        if (busy()) {
            error_.clear().add("es laeuft schon eine Uebertragung");
            return false;
        }
        reset();
        if (!check(image, size, header_, error_)) {
            state_ = SendState::Failed;
            return false;
        }
        if (station > 255) {
            state_ = SendState::Failed;
            error_.add("Station ").num(static_cast<std::uint32_t>(station)).add(" gibt es nicht (0..255)");
            return false;
        }
        image_ = image;
        size_ = size;
        force_ = force;
        node_ = station < 0 ? static_cast<std::uint8_t>(header_.node) : static_cast<std::uint8_t>(station);
        total_ = (size + data_per_frame - 1) / data_per_frame;
        state_ = SendState::WaitHello;
        if (reboot && node_ != node_unconfigured) {
            Frame iap{.id = node_, .length = 1, .data = {}};
            iap.data[0] = app_cmd_start_iap;
            request(iap, t_.wait_hello_ms, now_ms);
        } else {
            deadline_ = now_ms + t_.wait_hello_ms;
            waiting_ = true;
        }
        return true;
    }

    /// Abbrechen (die Station bleibt im Bootloader, bis ihr Fenster ablaeuft).
    void cancel() noexcept {
        if (!busy()) return;
        fail().add("abgebrochen");
    }

    /// Zeitueberschreitungen pruefen und ausstehende Frames senden.
    void poll(std::uint32_t now_ms) noexcept {
        if (!busy()) return;
        pump(now_ms);
        if (busy() && waiting_ && static_cast<std::int32_t>(now_ms - deadline_) >= 0) timeout(now_ms);
    }

    /// Ein empfangener Frame (alle; nur Antworten des Bootloaders werden ausgewertet).
    void on_frame(const Frame& f, std::uint32_t now_ms) noexcept {
        if (!busy() || (f.id & can_type_mask) != can_reply || (f.id & 0xFFu) != 0) return;
        const std::uint8_t from = static_cast<std::uint8_t>(f.id >> 16);
        const auto cmd = static_cast<Cmd>((f.id >> 8) & 0xFFu);
        if (from != node_ && !(state_ == SendState::End && cmd == Cmd::End && from == header_.node)) return;
        switch (state_) {
            case SendState::WaitHello:
                if (cmd == Cmd::Hello) got_info(f, now_ms);
                break;
            case SendState::Probe:
                if (cmd == Cmd::Query) got_info(f, now_ms);
                break;
            case SendState::Hold:
                if (cmd == Cmd::Query) {
                    keep_info(f);
                    evaluate(now_ms);
                }
                break;
            case SendState::Begin:
                if (cmd == Cmd::Begin) {
                    if (f.length < 1 || f.data[0] != 0) {
                        fail().add("BEGIN abgelehnt: ").add(status_name(f.length < 1 ? 255 : f.data[0]));
                        return;
                    }
                    state_ = SendState::Data;
                    acked_ = 0;
                    failures_ = 0;
                    send_window(now_ms);
                }
                break;
            case SendState::Data:
                if (cmd == Cmd::Data && f.length >= 3) data_ack(f, now_ms);
                break;
            case SendState::End:
                if (cmd == Cmd::End) {
                    if (f.length < 1 || f.data[0] != 0) {
                        const std::uint32_t crc = f.length >= 5 ? le32(&f.data[1]) : 0;
                        fail().add("END: ").add(status_name(f.length < 1 ? 255 : f.data[0])).add(" (CRC im Flash ")
                            .hex8(crc).add(", Paket ").hex8(header_.image_crc).add(")");
                        return;
                    }
                    node_ = from;  // ein bisher unkonfigurierter Knoten heisst jetzt wie sein Paket
                    go_start(now_ms);
                }
                break;
            case SendState::Start:
                if (cmd == Cmd::Start) {
                    if (f.length < 1 || f.data[0] != 0) {
                        fail().add("START: ").add(status_name(f.length < 1 ? 255 : f.data[0]));
                        return;
                    }
                    state_ = SendState::Done;
                    waiting_ = false;
                    has_pending_ = false;
                }
                break;
            default: break;
        }
    }

    [[nodiscard]] SendState state() const noexcept { return state_; }
    [[nodiscard]] bool busy() const noexcept {
        return state_ != SendState::Idle && state_ != SendState::Done && state_ != SendState::Failed;
    }
    [[nodiscard]] const char* error() const noexcept { return error_.c_str(); }
    /// Station am Bus (nach END die des Pakets, wenn sie vorher unkonfiguriert war).
    [[nodiscard]] std::uint8_t node() const noexcept { return node_; }
    [[nodiscard]] const AppHeader& header() const noexcept { return header_; }
    [[nodiscard]] std::uint32_t size() const noexcept { return size_; }
    /// Vom Bootloader bestaetigte Bytes.
    [[nodiscard]] std::uint32_t bytes_done() const noexcept {
        const std::uint32_t b = acked_ * data_per_frame;
        return b < size_ ? b : size_;
    }
    /// Die Station hatte dieses Paket schon: nur gestartet, nicht uebertragen.
    [[nodiscard]] bool up_to_date() const noexcept { return up_to_date_; }
    /// Info des Bootloaders (HELLO/QUERY): Protokoll, Version, Flags, Board, CRC der Firmware.
    [[nodiscard]] const std::array<std::uint8_t, 8>& bootloader_info() const noexcept { return info_; }
    /// Wiederholte DATA-Fenster (Statistik).
    [[nodiscard]] std::uint32_t repeated_windows() const noexcept { return repeats_; }

private:
    void reset() noexcept {
        state_ = SendState::Idle;
        error_.clear();
        header_ = AppHeader{};
        image_ = nullptr;
        size_ = total_ = acked_ = failures_ = repeats_ = 0;
        window_next_ = window_end_ = 0;
        has_pending_ = waiting_ = up_to_date_ = false;
        info_ = {};
        info_len_ = 0;
    }

    SenderText& fail() noexcept {
        state_ = SendState::Failed;
        waiting_ = false;
        has_pending_ = false;
        window_next_ = window_end_;
        return error_.clear();
    }

    /// Einen Frame senden und danach timeout_ms auf die Antwort warten.
    void request(const Frame& f, std::uint32_t timeout_ms, std::uint32_t now_ms) noexcept {
        pending_ = f;
        pending_timeout_ = timeout_ms;
        has_pending_ = true;
        waiting_ = false;
        window_next_ = window_end_;
        pump(now_ms);
    }

    void pump(std::uint32_t now_ms) noexcept {
        if (has_pending_) {
            if (!send_(ctx_, pending_)) return;
            has_pending_ = false;
            deadline_ = now_ms + pending_timeout_;
            waiting_ = true;
            return;
        }
        if (window_next_ < window_end_) {
            while (window_next_ < window_end_) {
                if (!send_(ctx_, data_frame(window_next_))) return;
                ++window_next_;
            }
            deadline_ = now_ms + t_.ack_ms;  // ab dem letzten Frame des Fensters
            waiting_ = true;
        }
    }

    [[nodiscard]] Frame command(Cmd c) const noexcept { return Frame{.id = command_id(node_, c), .length = 0, .data = {}}; }

    [[nodiscard]] Frame data_frame(std::uint32_t index) const noexcept {
        Frame f = command(Cmd::Data);
        const std::uint32_t at = index * data_per_frame;
        const std::uint32_t left = size_ - at;
        const std::uint32_t n = left < data_per_frame ? left : data_per_frame;
        f.data[0] = static_cast<std::uint8_t>(index);
        std::memcpy(&f.data[1], image_ + at, n);
        f.length = static_cast<std::uint8_t>(n + 1);
        return f;
    }

    void keep_info(const Frame& f) noexcept {
        info_ = f.data;
        info_len_ = f.length;
    }

    /// HELLO oder Antwort auf das Probe-QUERY: sofort festhalten.
    void got_info(const Frame& f, std::uint32_t now_ms) noexcept {
        keep_info(f);
        state_ = SendState::Hold;
        request(command(Cmd::Query), t_.query_ms, now_ms);
    }

    void evaluate(std::uint32_t now_ms) noexcept {
        if (info_len_ < 8 || info_[0] != PROTOCOL_VERSION) {
            fail().add("Station ").num(node_).add(": Bootloader mit Protokoll ").num(info_len_ > 0 ? info_[0] : 0)
                .add(", dieses Gateway spricht ").num(PROTOCOL_VERSION);
            return;
        }
        if ((info_[2] & info_app_valid) != 0 && le32(&info_[4]) == header_.image_crc && !force_) {
            up_to_date_ = true;
            go_start(now_ms);
            return;
        }
        state_ = SendState::Begin;
        Frame b = command(Cmd::Begin);
        b.length = 8;
        b.data[0] = static_cast<std::uint8_t>(size_);
        b.data[1] = static_cast<std::uint8_t>(size_ >> 8);
        b.data[2] = static_cast<std::uint8_t>(size_ >> 16);
        b.data[3] = static_cast<std::uint8_t>(header_.node);
        for (int i = 0; i < 4; ++i) b.data[4 + i] = static_cast<std::uint8_t>(header_.image_crc >> (8 * i));
        request(b, t_.begin_ms, now_ms);
    }

    void send_window(std::uint32_t now_ms) noexcept {
        has_pending_ = false;
        waiting_ = false;
        window_next_ = acked_;
        window_end_ = acked_ + window_frames < total_ ? acked_ + window_frames : total_;
        pump(now_ms);
    }

    void data_ack(const Frame& f, std::uint32_t now_ms) noexcept {
        if (f.data[0] != 0) {
            fail().add("DATA abgelehnt bei Frame ").num(acked_).add(": ").add(status_name(f.data[0]));
            return;
        }
        const std::uint32_t next = f.data[1] | (std::uint32_t{f.data[2]} << 8);
        // Framenummern sind 16 Bit (ab 65536 Frames = 448 KB, mehr als der Flash): kein Ueberlauf
        if (next <= acked_) return;  // verspaetete Wiederholung einer schon bekannten Bestaetigung
        if (next > total_) {
            fail().add("DATA: Bootloader bestaetigt Frame ").num(next).add(" von ").num(total_);
            return;
        }
        acked_ = next;
        failures_ = 0;
        if (acked_ >= total_) {
            state_ = SendState::End;
            request(command(Cmd::End), t_.end_ms, now_ms);
        } else {
            send_window(now_ms);
        }
    }

    void go_start(std::uint32_t now_ms) noexcept {
        state_ = SendState::Start;
        request(command(Cmd::Start), t_.start_ms, now_ms);
    }

    void timeout(std::uint32_t now_ms) noexcept {
        waiting_ = false;
        switch (state_) {
            case SendState::WaitHello:
                state_ = SendState::Probe;  // vielleicht wartet er schon (frueheres START_IAP)
                request(command(Cmd::Query), t_.query_ms, now_ms);
                break;
            case SendState::Probe: fail().add("Station ").num(node_).add(": kein Bootloader gemeldet"); break;
            case SendState::Hold: evaluate(now_ms); break;  // mit der Info aus HELLO
            case SendState::Begin: fail().add("BEGIN: keine Antwort"); break;
            case SendState::Data:
                if (++failures_ > t_.retries) {
                    fail().add("DATA: keine Antwort nach Frame ").num(acked_).add(" (").num(t_.retries).add(" Wiederholungen)");
                } else {
                    ++repeats_;
                    send_window(now_ms);
                }
                break;
            case SendState::End: fail().add("END: keine Antwort"); break;
            case SendState::Start: fail().add("START: keine Antwort"); break;
            default: break;
        }
    }

    SendFn send_;
    void* ctx_;
    SenderTiming t_;
    SendState state_ = SendState::Idle;
    SenderText error_;
    AppHeader header_{};
    const std::uint8_t* image_ = nullptr;
    std::uint32_t size_ = 0, total_ = 0, acked_ = 0, failures_ = 0, repeats_ = 0;
    std::uint32_t window_next_ = 0, window_end_ = 0;
    std::uint8_t node_ = 0;
    bool force_ = false, up_to_date_ = false;
    Frame pending_{};
    std::uint32_t pending_timeout_ = 0, deadline_ = 0;
    bool has_pending_ = false, waiting_ = false;
    std::array<std::uint8_t, 8> info_{};
    std::uint8_t info_len_ = 0;
};

}  // namespace sensact::boot
