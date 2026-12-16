#pragma once
#include "updateTrust.hpp"

namespace hc::update {
/// Done: every ROOT copy matches its carried file. Pending: an active update cannot take the
/// copies yet. Busy: a copy runs or another promotion holds the root. Foreign: a ROOT copy is
/// not a product file and is kept. Failed: the copy could not be written.
enum class PromotionStatus { Done, Pending, Busy, Foreign, Failed };
struct PromotionResult {
    PromotionStatus status_ = PromotionStatus::Done;
    std::vector<std::string> promoted_;  // ROOT names this call replaced
    std::string error_;                  // Failed: the update-promote-* code and details
    unsigned long win32_ = 0;            // Failed: the Win32 error, or 0
};
/// A plugin carried by a legacy updater waits for health acknowledgement before promotion.
/// Copies the carried root files that the installed inventory lists under layout::RootCarrier
/// to ROOT when the ROOT copy is missing or an older product-signed copy. A program and its
/// worker change together. Works on any writable volume and while an applied update awaits
/// its health check (the copies join that transaction). Never throws.
PromotionResult PromoteRootFiles(const Path& Root);
const char* PromotionStatusName(PromotionStatus Status);
struct RetireResult {
    bool retired_ = false;               // every listed ROOT copy was current and no update awaits its check
    std::vector<std::string> removed_;   // carried copies (inventory paths) this call deleted
    std::string error_;                  // why the carried copies were kept, when it is an error
};
/// Deletes the carried copies under layout::RootCarrier once they are no longer read: no applied
/// update awaits its health check (which verifies every inventory file, carriers included) and every
/// ROOT copy matches its carried file (promotion copies from them). Rollback restores from the
/// transaction's backups and the next update brings its own carriers, so neither needs them.
/// A carrier that differs from the inventory is a user's file and stays. A standard token that may not delete
/// (protected installation) fails at once with update-retire-access-denied; the elevated --promote retires
/// the carriers there after a successful promotion. Never throws.
RetireResult RetireCarriers(const Path& Root);
/// Moves the verified Prepared file over Target while another account still runs Target as an image:
/// a running image cannot be replaced but can be renamed, so the old file moves aside to
/// Target.hc-retired-<id> first and goes back when the second rename fails. Throws on failure.
void MoveOverRunningImage(const Path& Prepared, const Path& Target);
/// Deletes the Target.hc-retired-* files whose last user has exited. Returns how many were removed.
std::size_t RemoveRetiredImages(const Path& Target);
}
