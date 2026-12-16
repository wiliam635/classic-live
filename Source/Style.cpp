#include "Style.h"

namespace cl::style
{
namespace
{
struct Reader
{
    const juce::uint8* p;
    size_t size, at = 0;

    bool has (size_t n) const { return at + n <= size; }
    juce::uint32 u32() { auto v = ((juce::uint32) p[at] << 24) | ((juce::uint32) p[at + 1] << 16) | ((juce::uint32) p[at + 2] << 8) | p[at + 3]; at += 4; return v; }
    int u16() { auto v = (p[at] << 8) | p[at + 1]; at += 2; return v; }
    juce::uint32 vlq()
    {
        juce::uint32 v = 0;
        for (int i = 0; i < 4 && at < size; ++i)
        {
            const auto b = p[at++];
            v = (v << 7) | (b & 0x7f);
            if (! (b & 0x80)) break;
        }
        return v;
    }
};

struct Marker { int tick; juce::String name; };
struct TimeSig { int tick, beats, unit; };

struct Entry { int source; Rule rule; };
struct Segment { std::vector<juce::String> names; std::vector<Entry> entries; };

Rule makeRule (int dest, int ntr, int ntt, int highKey, int low, int high)
{
    Rule r;
    r.track = dest >= 8 && dest <= 15 ? dest - 8 : -1;
    r.rootFixed = ntr == 1;
    r.type = ntt & 0x7f;
    r.highKey = juce::jlimit (0, 11, highKey);
    r.low = juce::jlimit (0, 127, low);
    r.high = juce::jlimit (0, 127, high);
    r.rhythm = r.track == 0 || r.track == 1;
    return r;
}

void parseCasm (const juce::uint8* body, size_t size, std::vector<Segment>& segments)
{
    Reader r { body, size };
    while (r.has (8))
    {
        const auto id = juce::String::fromUTF8 ((const char*) r.p + r.at, 4);
        r.at += 4;
        const auto length = (size_t) r.u32();
        if (! r.has (length)) break;
        if (id == "CSEG")
        {
            Segment seg;
            Reader c { r.p + r.at, length };
            while (c.has (8))
            {
                const auto cid = juce::String::fromUTF8 ((const char*) c.p + c.at, 4);
                c.at += 4;
                const auto clen = (size_t) c.u32();
                if (! c.has (clen)) break;
                const auto* b = c.p + c.at;
                if (cid == "Sdec")
                {
                    auto text = juce::String::fromUTF8 ((const char*) b, (int) clen).trimEnd();
                    text = text.removeCharacters (juce::String::charToString (0));
                    for (auto& n : juce::StringArray::fromTokens (text, ",", {}))
                        if (n.trim().isNotEmpty()) seg.names.push_back (n.trim());
                }
                else if (cid == "Ctb2" && clen >= 28)
                    seg.entries.push_back ({ b[0], makeRule (b[9], b[22], b[23], b[24], b[25], b[26]) });
                else if (cid == "Ctab" && clen >= 25)
                    seg.entries.push_back ({ b[0], makeRule (b[9], b[19], b[20], b[21], b[22], b[23]) });
                c.at += clen;
            }
            segments.push_back (std::move (seg));
        }
        r.at += length;
    }
}

Rule defaultRule (int source)
{
    Rule r;
    if (source < 8) { r.track = -1; return r; }
    r.track = source - 8;
    r.rhythm = r.track == 0 || r.track == 1;
    r.rootFixed = r.track >= 3;
    r.type = r.rhythm ? 0 : (r.track == 2 ? 3 : 2);
    r.highKey = r.track == 2 ? 5 : 7;
    if (r.track == 2) { r.low = 24; r.high = 60; }
    return r;
}
} // namespace

std::shared_ptr<Style> parse (const void* data, size_t size, juce::String& error)
{
    Reader r { (const juce::uint8*) data, size };
    if (! r.has (14) || std::memcmp (r.p, "MThd", 4) != 0) { error = U ("Não é um arquivo de estilo (falta o cabeçalho MIDI)."); return nullptr; }
    r.at = 8;
    r.u16();                  // formato
    const int tracks = r.u16();
    const int division = r.u16();
    if (division <= 0 || (division & 0x8000)) { error = U ("Base de tempo do estilo não suportada."); return nullptr; }
    r.at = 14;

    auto result = std::make_shared<Style>();
    result->ppq = division;

    std::vector<Marker> markers;
    std::vector<TimeSig> signatures;
    struct Raw { int start, length, channel, note, velocity; };
    std::vector<Raw> notes;
    int endTick = 0;
    std::vector<Segment> segments;
    int trackCount = 0;

    while (r.has (8))
    {
        const auto id = juce::String::fromUTF8 ((const char*) r.p + r.at, 4);
        r.at += 4;
        const size_t length = r.u32();
        if (! r.has (length)) { length > size ? error = U ("Arquivo de estilo cortado.") : error = {}; break; }
        const auto* body = r.p + r.at;

        if (id == "MTrk" && trackCount++ < juce::jmax (1, tracks))
        {
            Reader t { body, length };
            int tick = 0, status = 0;
            struct On { int tick = -1, velocity = 0; };
            std::array<std::array<On, 128>, 16> on {};
            while (t.has (1))
            {
                tick += (int) t.vlq();
                if (! t.has (1)) break;
                int s = t.p[t.at];
                if (s == 0xff)
                {
                    if (! t.has (2)) break;
                    const int type = t.p[t.at + 1];
                    t.at += 2;
                    const auto len = (size_t) t.vlq();
                    if (! t.has (len)) break;
                    const auto* d = t.p + t.at;
                    if (type == 6 || type == 1)
                    {
                        const auto text = juce::String::fromUTF8 ((const char*) d, (int) len).trim();
                        if (type == 6) markers.push_back ({ tick, text });
                    }
                    else if (type == 0x51 && len >= 3 && result->tempo == 120.0 && tick == 0)
                        result->tempo = 60000000.0 / (double) ((d[0] << 16) | (d[1] << 8) | d[2]);
                    else if (type == 0x58 && len >= 2)
                        signatures.push_back ({ tick, d[0], 1 << d[1] });
                    t.at += len;
                    if (type == 0x2f) break;
                    continue;
                }
                if (s == 0xf0 || s == 0xf7)
                {
                    ++t.at;
                    const auto len = (size_t) t.vlq();
                    t.at += len;
                    continue;
                }
                if (s & 0x80) { status = s; ++t.at; }
                if (status == 0 || ! t.has (1)) break;
                const int hi = status & 0xf0, channel = status & 0x0f;
                if (hi == 0xc0 || hi == 0xd0) { ++t.at; continue; }
                if (! t.has (2)) break;
                const int a = t.p[t.at], b = t.p[t.at + 1];
                t.at += 2;
                if (hi == 0x90 && b > 0)
                    on[(size_t) channel][(size_t) a] = { tick, b };
                else if (hi == 0x80 || hi == 0x90)
                {
                    auto& o = on[(size_t) channel][(size_t) a];
                    if (o.tick >= 0)
                    {
                        notes.push_back ({ o.tick, juce::jmax (1, tick - o.tick), channel, a, o.velocity });
                        o.tick = -1;
                    }
                }
            }
            endTick = tick;
            for (int c = 0; c < 16; ++c)
                for (int n = 0; n < 128; ++n)
                    if (on[(size_t) c][(size_t) n].tick >= 0)
                        notes.push_back ({ on[(size_t) c][(size_t) n].tick, juce::jmax (1, tick - on[(size_t) c][(size_t) n].tick), c, n, on[(size_t) c][(size_t) n].velocity });
        }
        else if (id == "CASM")
            parseCasm (body, length, segments);

        r.at += length;
    }

    // partes: do marcador até o próximo
    std::vector<int> starts;
    for (size_t i = 0; i < markers.size(); ++i)
    {
        const auto& m = markers[i];
        if (m.name.startsWith ("SFF") || m.name.equalsIgnoreCase ("SInt")) continue;
        const int next = i + 1 < markers.size() ? markers[i + 1].tick : endTick;
        if (next <= m.tick) continue;
        Section s;
        s.name = m.name;
        s.length = next - m.tick;
        s.rules.fill (Rule {});
        for (int c = 0; c < 16; ++c) s.rules[(size_t) c] = defaultRule (c);
        for (auto& g : signatures)
            if (g.tick <= m.tick) { s.beats = g.beats; s.unit = g.unit; }
        starts.push_back (m.tick);
        result->sections.push_back (std::move (s));
    }
    if (result->sections.empty()) { error = U ("O estilo não tem partes (Intro, Main, Ending…)."); return nullptr; }

    for (auto& raw : notes)
        for (size_t i = 0; i < result->sections.size(); ++i)
        {
            auto& s = result->sections[i];
            if (raw.start < starts[i] || raw.start >= starts[i] + s.length) continue;
            const int start = raw.start - starts[i];
            s.notes.push_back ({ start, juce::jmin (raw.length, s.length - start), raw.channel, raw.note, raw.velocity });
            s.used[(size_t) raw.channel] = true;
            break;
        }
    for (auto& s : result->sections)
        std::stable_sort (s.notes.begin(), s.notes.end(), [] (const Note& a, const Note& b) { return a.start < b.start; });

    for (auto& seg : segments)
        for (auto& name : seg.names)
            if (auto i = result->indexOf (name); i >= 0)
                for (auto& e : seg.entries)
                    if (e.source < 16) result->sections[(size_t) i].rules[(size_t) e.source] = e.rule;
    return result;
}

std::shared_ptr<Style> load (const juce::File& file, juce::String& error)
{
    juce::MemoryBlock data;
    if (! file.loadFileAsData (data)) { error = U ("Não consegui ler o arquivo."); return nullptr; }
    auto style = parse (data.getData(), data.getSize(), error);
    if (style != nullptr) style->name = file.getFileNameWithoutExtension().replace (".T", " T").upToFirstOccurrenceOf (" T", false, false);
    return style;
}

//==============================================================================
juce::String chordName (const Chord& c)
{
    static const char* const roots[] { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
    static const char* const types[] { "", "m", "7", "maj7", "m7", "dim", "aug", "sus4", "sus2", "m7b5", "dim7", "6", "m6" };
    return juce::String (roots[c.root % 12]) + types[(int) c.type];
}

bool recognise (const std::array<bool, 128>& held, Chord& out)
{
    int mask = 0, bass = -1;
    for (int n = 0; n < 128; ++n)
        if (held[(size_t) n])
        {
            mask |= 1 << (n % 12);
            if (bass < 0) bass = n % 12;
        }
    if (bass < 0) return false;

    static const int templates[(int) ChordType::count] {
        0b000010010001,   // maior 0 4 7
        0b000010001001,   // menor 0 3 7
        0b010010010001,   // 7
        0b100010010001,   // maj7
        0b010010001001,   // m7
        0b000001001001,   // dim
        0b000100010001,   // aug
        0b000010100001,   // sus4
        0b000010000101,   // sus2
        0b010001001001,   // m7b5
        0b001001001001,   // dim7
        0b001010010001,   // 6
        0b001010001001 }; // m6
    auto rotate = [] (int m, int by) { return ((m >> by) | (m << (12 - by))) & 0xfff; };

    int bestScore = -1;
    Chord best { bass, ChordType::major };
    for (int root = 0; root < 12; ++root)
    {
        if (! (mask & (1 << root))) continue;
        const int rel = rotate (mask, root);
        for (int t = 0; t < (int) ChordType::count; ++t)
        {
            const int tpl = templates[t];
            if ((rel & tpl) != tpl) continue;
            int extras = 0;
            for (int bit = 0; bit < 12; ++bit) extras += ((rel & ~tpl) >> bit) & 1;
            int score = 100 - extras * 20 - (int) (t >= 5 ? 6 : 0);
            if (root == bass) score += 30;
            if (extras == 0) score += 15;
            if (score > bestScore) { bestScore = score; best = { root, (ChordType) t }; }
        }
    }
    if (bestScore < 0)
    {
        const int rel = rotate (mask, bass);
        best = { bass, (rel & (1 << 3)) && ! (rel & (1 << 4)) ? ChordType::minor : ChordType::major };
    }
    out = best;
    return true;
}

int transpose (int note, const Chord& chord, const Rule& rule)
{
    if (rule.rhythm) return note;
    // ajuste das notas da escala de Dó maior ao tipo de acorde (3ª, 5ª, 7ª)
    static const int table[(int) ChordType::count][12] {
        { 0,0,0,0,0,0,0,0,0,0,0,0 },          // maior
        { 0,0,0,0,-1,0,0,0,0,0,0,-1 },        // menor (dórico)
        { 0,0,0,0,0,0,0,0,0,0,0,-1 },         // 7
        { 0,0,0,0,0,0,0,0,0,0,0,0 },          // maj7
        { 0,0,0,0,-1,0,0,0,0,0,0,-1 },        // m7
        { 0,0,0,0,-1,0,0,-1,0,0,0,-2 },       // dim
        { 0,0,0,0,0,0,0,1,0,0,0,0 },          // aug
        { 0,0,0,0,1,0,0,0,0,0,0,0 },          // sus4
        { 0,0,0,0,-2,0,0,0,0,0,0,0 },         // sus2
        { 0,0,0,0,-1,0,0,-1,0,0,0,-1 },       // m7b5
        { 0,0,0,0,-1,0,0,-1,0,0,0,-2 },       // dim7
        { 0,0,0,0,0,0,0,0,0,0,0,0 },          // 6
        { 0,0,0,0,-1,0,0,0,0,0,0,-1 } };      // m6
    int n = note;
    if (rule.type != 0) n += table[(int) chord.type][note % 12];
    const int root = chord.root % 12;
    n += rule.rootFixed ? (root > 6 ? root - 12 : root) : (root > rule.highKey ? root - 12 : root);
    if (rule.high - rule.low >= 12)
    {
        while (n < rule.low) n += 12;
        while (n > rule.high) n -= 12;
    }
    return juce::jlimit (0, 127, n);
}

//==============================================================================
void Player::setStyle (std::shared_ptr<const Style> next)
{
    current = std::move (next);
    runState = State::stopped;
    section = -1;
    main = 0;
    nextSection = switchAt = switchTo = afterSwitch = -1;
    playing.clear();
    sectionIndexForDisplay = -1;
}

juce::String Player::sectionName() const
{
    const int i = section;
    return current != nullptr && i >= 0 && i < (int) current->sections.size() ? current->sections[(size_t) i].name : juce::String();
}

void Player::start (bool syncStart)
{
    if (current == nullptr) return;
    const int index = current->indexOf ("Main " + juce::String::charToString ((juce::juce_wchar) ('A' + main)));
    if (index < 0) return;
    nextSection = switchAt = switchTo = afterSwitch = -1;
    enterRequest = index;
    runState = syncStart ? State::waiting : State::running;
}

void Player::startIntro (int variation)
{
    if (current == nullptr) return;
    const int intro = current->indexOf ("Intro " + juce::String::charToString ((juce::juce_wchar) ('A' + variation)));
    const int mainIndex = current->indexOf ("Main " + juce::String::charToString ((juce::juce_wchar) ('A' + main)));
    if (intro < 0) { start (false); return; }
    switchAt = switchTo = afterSwitch = -1;
    enterRequest = intro;
    nextSection = mainIndex;
    runState = State::running;
}

void Player::stop()
{
    stopRequested = true;
    if (runState == State::waiting) runState = State::stopped;
}

void Player::chordPressed()
{
    if (runState == State::waiting) runState = State::running;
}

void Player::requestMain (int variation)
{
    main = juce::jlimit (0, 3, variation);
    if (current == nullptr || runState != State::running || section < 0) return;
    const auto letter = juce::String::charToString ((juce::juce_wchar) ('A' + main));
    const int target = current->indexOf ("Main " + letter);
    if (target < 0) return;
    const auto& now = current->sections[(size_t) section];
    if (now.name.startsWithIgnoreCase ("Intro") || now.name.startsWithIgnoreCase ("Fill"))
    {
        nextSection = target;
        return;
    }
    const int fill = current->indexOf ("Fill In " + letter + letter);
    const int bar = now.barTicks (current->ppq);
    switchAt = juce::jmin (now.length, (int) std::ceil (position / bar - 1e-6) * bar);
    switchTo = fill >= 0 ? fill : target;
    afterSwitch = fill >= 0 ? target : -1;
}

void Player::requestFill()
{
    if (current == nullptr || runState != State::running || section < 0) return;
    const auto letter = juce::String::charToString ((juce::juce_wchar) ('A' + main));
    const int fill = current->indexOf ("Fill In " + letter + letter);
    const int target = current->indexOf ("Main " + letter);
    if (fill < 0 || target < 0) return;
    const auto& now = current->sections[(size_t) section];
    const int bar = now.barTicks (current->ppq);
    switchAt = juce::jmin (now.length, (int) std::ceil (position / bar - 1e-6) * bar);
    switchTo = fill;
    afterSwitch = target;
}

void Player::requestEnding (int variation)
{
    if (current == nullptr || runState != State::running || section < 0) return;
    const int target = current->indexOf ("Ending " + juce::String::charToString ((juce::juce_wchar) ('A' + variation)));
    if (target < 0) return;
    const auto& now = current->sections[(size_t) section];
    const int bar = now.barTicks (current->ppq);
    switchAt = juce::jmin (now.length, (int) std::ceil (position / bar - 1e-6) * bar);
    switchTo = target;
    afterSwitch = -1;
}

void Player::setChord (const Chord& c)
{
    if (c == chord_) return;
    chord_ = c;
    chordDirty = true;
}

void Player::emitNote (const Section& s, const Note& note, std::array<juce::MidiBuffer, numTracks>& out, int at, int startTick)
{
    const auto& rule = s.rules[(size_t) note.source];
    if (rule.track < 0 || rule.track >= numTracks) return;
    const int pitch = transpose (note.note, chord_, rule);
    out[(size_t) rule.track].addEvent (juce::MidiMessage::noteOn (1, pitch, (juce::uint8) juce::jlimit (1, 127, note.velocity)), at);
    playing.push_back ({ rule.track, pitch, note.note, note.source, startTick + note.length, note.velocity });
}

void Player::closeNotes (std::array<juce::MidiBuffer, numTracks>& out, int at, bool)
{
    for (auto& p : playing)
        out[(size_t) p.track].addEvent (juce::MidiMessage::noteOff (1, p.note), at);
    playing.clear();
}

void Player::retrigger (std::array<juce::MidiBuffer, numTracks>& out, int at)
{
    if (current == nullptr || section < 0) return;
    const auto& s = current->sections[(size_t) section];
    for (auto& p : playing)
    {
        const auto& rule = s.rules[(size_t) p.source];
        if (rule.rhythm) continue;
        const int pitch = transpose (p.original, chord_, rule);
        if (pitch == p.note) continue;
        out[(size_t) p.track].addEvent (juce::MidiMessage::noteOff (1, p.note), at);
        out[(size_t) p.track].addEvent (juce::MidiMessage::noteOn (1, pitch, (juce::uint8) juce::jlimit (1, 127, p.velocity)), at);
        p.note = pitch;
    }
}

void Player::enter (int index, std::array<juce::MidiBuffer, numTracks>& out, int at)
{
    closeNotes (out, at, false);
    section = index;
    sectionIndexForDisplay = index;
    position = 0.0;
}

void Player::releaseAll (std::array<juce::MidiBuffer, numTracks>& out)
{
    closeNotes (out, 0, false);
}

void Player::process (std::array<juce::MidiBuffer, numTracks>& out, int numSamples, double sampleRate, double bpm)
{
    if (stopRequested)
    {
        stopRequested = false;
        closeNotes (out, 0, false);
        runState = State::stopped;
        section = -1;
        sectionIndexForDisplay = -1;
        nextSection = switchAt = switchTo = afterSwitch = -1;
        enterRequest = -1;
        return;
    }
    if (current == nullptr || runState != State::running) return;
    if (enterRequest >= 0)
    {
        enter (enterRequest, out, 0);
        enterRequest = -1;
    }
    if (section < 0) return;

    const double perSample = juce::jmax (1.0, bpm) / 60.0 * current->ppq / sampleRate;   // ticks por amostra
    double remaining = perSample * numSamples, at = 0.0;

    if (chordDirty)
    {
        retrigger (out, 0);
        chordDirty = false;
    }

    int guard = 0;
    while (remaining > 1e-9 && section >= 0 && guard++ < 64)
    {
        const auto& s = current->sections[(size_t) section];
        double boundary = s.length;
        const bool switching = switchAt >= 0 && switchAt < boundary && switchAt >= position - 1e-6;
        if (switching) boundary = switchAt;
        const double step = juce::jmin (remaining, juce::jmax (0.0, boundary - position));
        const double from = position, to = position + step;

        auto sampleOf = [&] (double tick) { return juce::jlimit (0, numSamples - 1, (int) std::lround (at + (tick - from) / perSample)); };

        for (auto it = playing.begin(); it != playing.end();)
        {
            if (it->end <= to)
            {
                out[(size_t) it->track].addEvent (juce::MidiMessage::noteOff (1, it->note), sampleOf (juce::jmax ((double) it->end, from)));
                it = playing.erase (it);
            }
            else
                ++it;
        }

        auto first = std::lower_bound (s.notes.begin(), s.notes.end(), (int) std::ceil (from - 1e-9),
                                       [] (const Note& n, int tick) { return n.start < tick; });
        for (; first != s.notes.end() && first->start < to; ++first)
            emitNote (s, *first, out, sampleOf ((double) first->start), first->start);

        position = to;
        remaining -= step;
        at += step / perSample;

        if (position < boundary - 1e-6) continue;

        if (switching)
        {
            enter (switchTo, out, sampleOf (position));
            nextSection = afterSwitch;
            switchAt = switchTo = afterSwitch = -1;
            continue;
        }
        if (s.name.startsWithIgnoreCase ("Ending"))
        {
            closeNotes (out, juce::jlimit (0, numSamples - 1, (int) std::lround (at)), false);
            runState = State::stopped;
            section = -1;
            sectionIndexForDisplay = -1;
            break;
        }
        if (nextSection >= 0)
        {
            const int target = nextSection;
            nextSection = -1;
            enter (target, out, juce::jlimit (0, numSamples - 1, (int) std::lround (at)));
        }
        else if (s.name.startsWithIgnoreCase ("Intro") || s.name.startsWithIgnoreCase ("Fill"))
        {
            const int m = current->indexOf ("Main " + juce::String::charToString ((juce::juce_wchar) ('A' + main)));
            enter (m >= 0 ? m : 0, out, juce::jlimit (0, numSamples - 1, (int) std::lround (at)));
        }
        else
        {
            for (auto& p : playing) p.end -= s.length;   // notas que atravessam a volta do laço
            position = 0.0;
        }
        if (s.length <= 0) break;
    }
}
} // namespace cl::style
