/***************************************************************************
 * process_compactstage — make a stage that holds full copies of its group's rows keep only the
 * rows it added (formats/addedrows.md).
 *
 *   process_compactstage --session S --group G --stage T [--push-shared 0|1] [--dry-run 0|1]
 *
 * A stage Add Residual Spikes wrote before 2026-11-30 holds a full copy of each .res/.spk/.fet:
 * the group's rows and the rows it added.  This finds the added rows, writes the index
 * S.addrows.G.T and a delta S.<type>add[.<method>].G.T per full copy, then removes the copies.
 *
 * The added rows are the ones the stage's .spkx names (Add Residual Spikes records every row it
 * adds there), else those its .res holds beyond the group's, matched by time (a tie -- an added
 * row at a group row's time -- resolved by the .spk record).  The group's rows in the stage must
 * be the group's files' rows: where one differs (a realign made in the stage) nothing is written
 * unless --push-shared 1, which writes the stage's rows into the group's files, as Klusters
 * saves a change to them from such a stage.  A full copy with no group file of its rows (a feature
 * space only the stage has) is kept as it is.
 *
 * Exit: 0 compacted, or nothing to do (no full copy; already compact); 1 an error (nothing
 * written); 2 refused (rows differ without --push-shared; the added rows cannot be found).
 ***************************************************************************/
#include <neurosuite/core/addedrows.hpp>
#include <neurosuite/core/custody.hpp>
#include <neurosuite/core/neurofileio.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace ar = neurosuite::addedrows;
namespace cst = neurosuite::custody;
namespace fs = std::filesystem;

namespace {

struct Copy {
    std::string own;            ///< <shared>.<stage>, the full copy
    std::string shared;         ///< the group's file of the same rows
    std::string type;           ///< res / spk / fet
    std::string method;
    std::int64_t header = 0;
    std::int64_t rec = 0;       ///< record bytes; 0 when kept (no group file of its rows)
    std::int64_t differ = 0;    ///< the group's rows that differ in the stage
    std::string why;            ///< why it is kept
};

bool boolOf(const std::string& v) { return v != "0" && v != "false" && v != "no"; }

std::int64_t sizeOf(const std::string& p)
{
    std::error_code ec;
    const auto n = fs::file_size(p, ec);
    return ec ? -1 : static_cast<std::int64_t>(n);
}

/** Record @p row of an .spk-like file (no header) of @p rec bytes. */
bool recordAt(std::ifstream& f, std::int64_t row, std::int64_t rec, std::vector<char>& out)
{
    out.resize(static_cast<std::size_t>(rec));
    f.clear();
    f.seekg(row * rec);
    return static_cast<bool>(f.read(out.data(), rec));
}

int usage()
{
    std::fprintf(stderr, "usage: process_compactstage --session S --group G --stage T [--push-shared 0|1] [--dry-run 0|1]\n");
    return 1;
}

} // namespace

int main(int argc, char** argv)
{
    std::string session, stage;
    int group = -1;
    bool pushShared = false, dryRun = false;
    for (int i = 1; i < argc; ++i) {
        const std::string k = argv[i];
        if (i + 1 >= argc) return usage();
        const std::string v = argv[++i];
        if (k == "--session") session = v;
        else if (k == "--group") group = std::atoi(v.c_str());
        else if (k == "--stage") stage = v;
        else if (k == "--push-shared") pushShared = boolOf(v);
        else if (k == "--dry-run") dryRun = boolOf(v);
        else return usage();
    }
    if (session.empty() || stage.empty() || group < 1) return usage();

    const fs::path sp(session);
    const fs::path dir = sp.has_parent_path() ? sp.parent_path() : fs::path(".");
    const std::string baseName = sp.filename().string();
    const std::string base = (dir / baseName).string();
    const std::string index = ar::indexPath(base, group, stage);
    if (fs::exists(index)) {
        std::printf("%s: the stage already keeps only its added rows; nothing to do\n", fs::path(index).filename().c_str());
        return 0;
    }

    // ── the stage's full copies ──
    std::vector<Copy> copies;
    std::error_code ec;
    for (const fs::directory_entry& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file()) continue;
        const std::string name = e.path().filename().string();
        const cst::Anchor a = cst::parseAnchor(name);
        if (!a.ok || a.base != baseName || a.group != group || a.suffix != stage || !ar::overlayType(a.type)) continue;
        Copy c;
        c.own = e.path().string();
        c.shared = c.own.substr(0, c.own.size() - stage.size() - 1);
        c.type = a.type;
        c.method = a.method;
        c.header = ar::headerBytes(a.type);
        copies.push_back(c);
    }
    if (copies.empty()) {
        std::printf("stage %s of group %d holds no full copy of a .res/.spk/.fet; nothing to do\n", stage.c_str(), group);
        return 0;
    }

    // ── the added rows ──
    const Copy* res = nullptr;
    for (const Copy& c : copies)
        if (c.type == "res" && fs::exists(c.shared)) { res = &c; break; }
    if (!res) {
        std::fprintf(stderr, "no .res full copy of stage %s with a group .res beside it: the added rows cannot be found\n", stage.c_str());
        return 2;
    }
    bool okS = false, okO = false;
    const std::vector<std::int64_t> sharedTimes = neurofileio::readResAuto(res->shared, &okS);
    const std::vector<std::int64_t> ownTimes = neurofileio::readResAuto(res->own, &okO);
    if (!okS || !okO) {
        std::fprintf(stderr, "cannot read %s\n", (okS ? res->own : res->shared).c_str());
        return 1;
    }
    ar::Index idx;
    idx.nShared = static_cast<std::int64_t>(sharedTimes.size());
    std::string how;
    // The .spkx names every row Add Residual Spikes added (and the rows of the stage it was made
    // from, carried): the rows themselves, whatever their times.
    // (.spkx is not a custody type: <base>.spkx.<method>.<group>.<stage> is matched by name)
    const std::string spkxHead = baseName + ".spkx.", spkxTail = "." + std::to_string(group) + "." + stage;
    for (const fs::directory_entry& e : fs::directory_iterator(dir, ec)) {
        const std::string name = e.path().filename().string();
        if (!e.is_regular_file() || name.size() <= spkxHead.size() + spkxTail.size() || name.rfind(spkxHead, 0) != 0
            || name.compare(name.size() - spkxTail.size(), spkxTail.size(), spkxTail) != 0) continue;
        const neurofileio::SpkxFile x = neurofileio::readSpkx(e.path().string());
        if (x.ok && x.nSpikes == static_cast<std::int64_t>(ownTimes.size())
            && static_cast<std::int64_t>(x.rows.size()) + idx.nShared == x.nSpikes) {
            idx.positions = x.rows;
            how = "the rows its " + e.path().filename().string() + " names";
            break;
        }
    }
    if (how.empty()) {
        ar::Alignment al = ar::alignByTimes(sharedTimes, ownTimes);
        if (!al.ok) {
            std::fprintf(stderr, "the stage's rows are not the group's with rows added (%s), and no .spkx names its added rows: "
                                 "nothing written\n", al.error.c_str());
            return 2;
        }
        // a tie (an added row at a group row's time): the .spk record says which is the group's
        const Copy* spk = nullptr;
        for (const Copy& c : copies)
            if (c.type == "spk" && fs::exists(c.shared)) { spk = &c; break; }
        if (spk) {
            const std::int64_t rec = ar::recordBytes(spk->shared, 0, idx.nShared);
            std::ifstream fo(spk->own, std::ios::binary), fsh(spk->shared, std::ios::binary);
            if (rec > 0 && fo && fsh) {
                std::vector<char> a, b;
                al = ar::resolveTies(sharedTimes, ownTimes, al, [&](std::int64_t p, std::int64_t j) {
                    return recordAt(fo, p, rec, a) && recordAt(fsh, j, rec, b) && a == b;
                });
            }
        }
        idx.positions = al.added;
        how = "the rows its .res holds beyond the group's, by time";
    }
    idx.ok = true;
    const std::string bad = ar::validate(idx);
    if (!bad.empty()) {
        std::fprintf(stderr, "the added rows found are not an index: %s\n", bad.c_str());
        return 1;
    }

    // ── each copy: its record size, and the group's rows that differ there ──
    std::vector<std::string> differing;
    for (Copy& c : copies) {
        if (!fs::exists(c.shared)) { c.why = "no group file " + fs::path(c.shared).filename().string(); continue; }
        c.rec = ar::recordBytes(c.shared, c.header, idx.nShared);
        if (c.rec <= 0) {
            c.rec = 0;
            c.why = fs::path(c.shared).filename().string() + " does not hold the group's " + std::to_string(idx.nShared) + " rows";
            continue;
        }
        if (sizeOf(c.own) != c.header + idx.total() * c.rec) {
            std::fprintf(stderr, "%s does not hold the stage's %lld rows of %s's record size: nothing written\n",
                         fs::path(c.own).filename().c_str(), static_cast<long long>(idx.total()), fs::path(c.shared).filename().c_str());
            return 1;
        }
        c.differ = ar::sharedRowsDiffering(c.own, c.shared, c.header, idx);
        if (c.differ < 0) {
            std::fprintf(stderr, "cannot compare %s with %s\n", c.own.c_str(), c.shared.c_str());
            return 1;
        }
        if (c.differ > 0) differing.push_back(fs::path(c.own).filename().string() + ": " + std::to_string(c.differ) + " row(s)");
    }

    std::printf("stage %s, group %d: %lld group row(s), %zu added (%s)\n", stage.c_str(), group,
                static_cast<long long>(idx.nShared), idx.positions.size(), how.c_str());
    if (!differing.empty()) {
        std::printf("the group's rows differ in the stage (a realign or nudge made there):\n");
        for (const std::string& d : differing) std::printf("  %s\n", d.c_str());
        if (!pushShared) {
            std::fprintf(stderr, "nothing written: run with --push-shared 1 to write the stage's rows into the group's files "
                                 "(every stage that shares them then sees them)\n");
            return 2;
        }
    }
    std::int64_t before = 0, after = 0;
    for (const Copy& c : copies) {
        before += sizeOf(c.own);
        if (c.rec == 0) {
            after += sizeOf(c.own);
            std::printf("  %s: kept as a full copy (%s)\n", fs::path(c.own).filename().c_str(), c.why.c_str());
        } else {
            after += c.header + static_cast<std::int64_t>(idx.positions.size()) * c.rec;
            std::printf("  %s -> %s%s\n", fs::path(c.own).filename().c_str(),
                        fs::path(ar::deltaPathFor(c.shared, stage)).filename().c_str(),
                        c.differ > 0 ? (", and its " + std::to_string(c.differ) + " changed group row(s) into "
                                        + fs::path(c.shared).filename().string()).c_str() : "");
        }
    }
    std::printf("%lld bytes -> %lld bytes\n", static_cast<long long>(before), static_cast<long long>(after));
    if (dryRun) {
        std::printf("dry run: nothing written\n");
        return 0;
    }

    // ── write: every file beside its target first, then into place; the index last but one, the
    // copies removed last (an interrupted run leaves the full copies, which Klusters reads while
    // there is no index) ──
    const std::string tmp = ".compacting";
    std::vector<std::pair<std::string, std::string>> moves;      // from, to
    auto cleanup = [&]() {
        for (const auto& m : moves) fs::remove(m.first, ec);
        fs::remove(index + tmp, ec);
    };
    for (const Copy& c : copies) {
        if (c.rec == 0) continue;
        const std::string delta = ar::deltaPathFor(c.shared, stage);
        const ar::SplitResult r = ar::split(c.own, c.shared, "", c.header, idx, delta + tmp, c.shared + tmp);
        if (!r.ok) {
            cleanup();
            std::fprintf(stderr, "could not split %s: %s; nothing written\n", c.own.c_str(), r.error.c_str());
            return 1;
        }
        if (r.sharedChanged) moves.emplace_back(c.shared + tmp, c.shared);
        moves.emplace_back(delta + tmp, delta);
    }
    std::string err;
    if (!ar::writeIndex(index + tmp, idx, &err)) {
        cleanup();
        std::fprintf(stderr, "could not write %s: %s; nothing written\n", index.c_str(), err.c_str());
        return 1;
    }
    for (const auto& m : moves) {
        fs::rename(m.first, m.second, ec);
        if (ec) {
            std::fprintf(stderr, "could not move %s into place: %s (the stage still reads its full copies)\n",
                         m.first.c_str(), ec.message().c_str());
            return 1;
        }
    }
    fs::rename(index + tmp, index, ec);
    if (ec) {
        std::fprintf(stderr, "could not move %s into place: %s (the stage still reads its full copies)\n", index.c_str(),
                     ec.message().c_str());
        return 1;
    }
    for (const Copy& c : copies)
        if (c.rec != 0) fs::remove(c.own, ec);
    std::printf("compacted: %s written; the full copies removed\n", fs::path(index).filename().c_str());
    return 0;
}
