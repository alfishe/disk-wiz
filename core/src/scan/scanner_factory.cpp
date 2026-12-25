// scanner_factory.cpp — pick the best backend for a target (TDD 00 §5.1, doc 04 §1).
#include "wtng/change_tracker.hpp"
#include "wtng/scanner.hpp"

namespace wtng {

// Implemented once per OS under platform/{win,linux,mac}/. Returns the platform's fast
// scanner, or nullptr if none is available (e.g. no privileges / unsupported filesystem),
// in which case we fall back to the portable walker.
std::unique_ptr<Scanner> make_platform_scanner(const ScanTarget&, const ScanOptions&);

#if !defined(_WIN32) && !defined(__linux__)
ChangeTracker* platform_change_tracker() { return nullptr; }
#endif

namespace {

// A scanner without a history of its own, given the platform's.
class TrackedScanner final : public Scanner {
public:
    TrackedScanner(std::unique_ptr<Scanner> inner, ChangeTracker& tracker)
        : inner_(std::move(inner)), tracker_(tracker) {}

    ScannerCaps capabilities() const noexcept override { return inner_->capabilities(); }
    std::string_view name() const noexcept override { return inner_->name(); }
    ScanError scan(const ScanTarget& target, const ScanOptions& opts, BatchSink& sink,
                   std::stop_token cancel) override {
        return inner_->scan(target, opts, sink, cancel);
    }
    std::string get_current_checkpoint(const ScanTarget& target) override {
        return target.roots.empty() ? std::string() : tracker_.checkpoint(target.roots[0]);
    }
    ScanError estimate_delta(const ScanTarget& target, const ScanOptions& opts, DeltaEstimate& out) override {
        struct Count : DeltaBatchSink {
            std::uint64_t n = 0;
            void emit_delta(const DeltaEvent&) override { ++n; }
        } count;
        const ScanError err = scan_delta(target, opts, count, {});
        out = {count.n, 0};
        return err;
    }
    ScanError scan_delta(const ScanTarget& target, const ScanOptions& opts, DeltaBatchSink& sink,
                         std::stop_token cancel) override {
        if (target.roots.empty()) return ScanError::Io;
        return tracker_.changes(target.roots[0], opts.checkpoint, sink, cancel);
    }

private:
    std::unique_ptr<Scanner> inner_;
    ChangeTracker& tracker_;
};

std::unique_ptr<Scanner> select_scanner(const ScanTarget& target, const ScanOptions& opts) {
    if (opts.scanner_override == "generic-walk") {
        return make_generic_walker();
    }
    if (!opts.scanner_override.empty()) {
        if (auto scanner = make_platform_scanner(target, opts)) return scanner;
    }
    if (opts.prefer_raw) {
        if (auto fast = make_platform_scanner(target, opts)) return fast;
    }
    return make_generic_walker();
}

} // namespace

std::unique_ptr<Scanner> make_scanner(const ScanTarget& target, const ScanOptions& opts) {
    auto scanner = select_scanner(target, opts);
    ChangeTracker* tracker = opts.track_changes ? platform_change_tracker() : nullptr;
    if (scanner && tracker) return std::make_unique<TrackedScanner>(std::move(scanner), *tracker);
    return scanner;
}

} // namespace wtng
