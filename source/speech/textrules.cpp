// SPDX-License-Identifier: MIT
#include "speech/textrules.h"

#include <cctype>
#include <cstring>
#include <vector>

namespace speech {

namespace {

struct Token {
    std::string lead, core, trail;  // "(", "Hello", ")."
    std::string low;                // core in lowercase
};

bool wordChar(char c) { return std::isalnum((unsigned char)c) || c == '\'' || c == '-' || (unsigned char)c >= 0x80; }

std::vector<Token> tokenize(const std::string &s)
{
    std::vector<Token> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ')
            i++;
        size_t j = s.find(' ', i);
        if (j == std::string::npos)
            j = s.size();
        if (j > i) {
            std::string w = s.substr(i, j - i);
            Token t;
            size_t a = 0, b = w.size();
            while (a < b && !wordChar(w[a]))
                a++;
            while (b > a && !wordChar(w[b - 1]))
                b--;
            // A trailing "-" or "'" belongs to the punctuation.
            t.lead = w.substr(0, a);
            t.core = w.substr(a, b - a);
            t.trail = w.substr(b);
            for (char c : t.core)
                t.low += (char)std::tolower((unsigned char)c);
            out.push_back(std::move(t));
        }
        i = j;
    }
    return out;
}

bool isFiller(const std::string &w)
{
    static const char *fillers[] = {"um", "umm", "ummm", "uh", "uhh", "uhm", "er", "erm", "hmm", "hm", "mm", "mmm"};
    for (const char *f : fillers)
        if (w == f)
            return true;
    return false;
}

bool endsSentence(const std::string &out)
{
    size_t i = out.size();
    while (i > 0 && out[i - 1] == ' ')
        i--;
    return i == 0 || strchr(".!?\n", out[i - 1]);
}

// "I", "I'm", "OK", "NASA": words that keep their capitals.
bool keepsCapital(const std::string &w)
{
    if (w == "I" || w.compare(0, 2, "I'") == 0)
        return true;
    return w.size() > 1 && std::isupper((unsigned char)w[0]) && std::isupper((unsigned char)w[1]);
}

void setFirstCase(std::string &w, bool upper)
{
    for (char &c : w)
        if (std::isalpha((unsigned char)c)) {
            c = (char)(upper ? std::toupper((unsigned char)c) : std::tolower((unsigned char)c));
            return;
        }
}

class Builder {
public:
    std::string out;
    struct Word {
        size_t at;
        std::string low;
    };
    std::vector<Word> words;  // where each word starts, since the last sentence break
    enum class Next { Keep, Upper, Lower } next = Next::Keep;

    void word(Token t)
    {
        if (next == Next::Upper)
            setFirstCase(t.core, true);
        else if (next == Next::Lower && !keepsCapital(t.core))
            setFirstCase(t.core, false);
        next = Next::Keep;
        if (!out.empty() && out.back() != ' ' && out.back() != '\n')
            out += ' ';
        words.push_back({out.size(), t.low});
        out += t.lead + t.core + t.trail;
        if (!t.trail.empty() && strchr(".!?", t.trail.back()))
            words.clear();
    }
    void trimEnd(const char *strip)
    {
        while (!out.empty() && strchr(strip, out.back()))
            out.pop_back();
    }
    void punct(const char *p)
    {
        trimEnd(" .,!?;:");
        if (out.empty())
            return;
        out += p;
        if (strchr(".!?", p[strlen(p) - 1])) {
            next = Next::Upper;
            words.clear();
        } else {
            next = Next::Lower;
        }
    }
    void newline(int n)
    {
        trimEnd(" ");
        for (int i = 0; i < n; i++)
            out += '\n';
        next = Next::Upper;
        words.clear();
    }
    // Removes the sentence being said (back to the last break). False if
    // there was nothing to remove.
    bool scratch()
    {
        trimEnd(" ");
        if (out.empty())
            return false;
        size_t cut = out.size();
        // Skip the current sentence's own end mark, then back to a break.
        while (cut > 0 && strchr(".!?,", out[cut - 1]))
            cut--;
        while (cut > 0 && !strchr(".!?\n", out[cut - 1]))
            cut--;
        out.erase(cut);
        trimEnd(" ");
        words.clear();
        next = endsSentence(out) ? Next::Upper : Next::Keep;
        return true;
    }
};

struct Command {
    std::vector<const char *> words;
    enum Kind { Newline, Paragraph, Punct, Scratch } kind;
    const char *text;  // Punct
    bool only_at_end;  // ambiguous words ("period"): only last, or before a line break
};

const Command kCommands[] = {
    {{"new", "paragraph"}, Command::Paragraph, nullptr, false},
    {{"new", "line"}, Command::Newline, nullptr, false},
    {{"next", "line"}, Command::Newline, nullptr, false},
    {{"question", "mark"}, Command::Punct, "?", false},
    {{"exclamation", "mark"}, Command::Punct, "!", false},
    {{"exclamation", "point"}, Command::Punct, "!", false},
    {{"full", "stop"}, Command::Punct, ".", false},
    {{"dot", "dot", "dot"}, Command::Punct, "...", false},
    {{"ellipsis"}, Command::Punct, "...", false},
    {{"comma"}, Command::Punct, ",", false},
    {{"period"}, Command::Punct, ".", true},
    {{"scratch", "that"}, Command::Scratch, nullptr, false},
    {{"delete", "that"}, Command::Scratch, nullptr, false},
};

// The command starting at tokens[i], or null.
const Command *commandAt(const std::vector<Token> &t, size_t i)
{
    for (const Command &c : kCommands) {
        if (i + c.words.size() > t.size())
            continue;
        bool match = true;
        for (size_t k = 0; k < c.words.size() && match; k++)
            match = t[i + k].low == c.words[k];
        if (!match)
            continue;
        if (c.only_at_end) {
            size_t after = i + c.words.size();
            if (after < t.size()) {
                const Command *n = commandAt(t, after);
                if (!n || (n->kind != Command::Newline && n->kind != Command::Paragraph))
                    continue;
            }
        }
        return &c;
    }
    return nullptr;
}

std::string joinWords(const std::vector<std::string> &w, size_t from, size_t to, const char *sep)
{
    std::string s;
    for (size_t i = from; i < to; i++) {
        if (i > from)
            s += sep;
        s += w[i];
    }
    return s;
}

// An emoji by a name of 1-3 words, as ":code:" ("" if none).
std::string emojiFor(const std::vector<std::string> &w, size_t from, size_t to,
                     const std::function<std::string(const std::string &)> &emoji)
{
    for (const char *sep : {"_", "", "-"}) {
        std::string code = emoji(joinWords(w, from, to, sep));
        if (!code.empty())
            return code;
        if (to - from == 1)
            break;
    }
    return {};
}

}  // namespace

Dictated applyTextRules(const std::string &heard, const TextStyle &style,
                        const std::function<std::string(const std::string &)> &emoji)
{
    Dictated d;
    std::vector<Token> t = tokenize(heard);
    Builder b;
    for (size_t i = 0; i < t.size();) {
        if (const Command *c = commandAt(t, i)) {
            switch (c->kind) {
            case Command::Newline: b.newline(1); break;
            case Command::Paragraph: b.newline(2); break;
            case Command::Punct: b.punct(c->text); break;
            case Command::Scratch:
                if (!b.scratch())
                    d.scratch_previous = true;
                break;
            }
            i += c->words.size();
            continue;
        }
        if (style.drop_fillers && isFiller(t[i].low)) {
            // "Um, so..." at a sentence start: "So...".
            if (endsSentence(b.out) && b.next == Builder::Next::Keep)
                b.next = Builder::Next::Upper;
            i++;
            continue;
        }
        if (t[i].low == "emoji" || t[i].low == "emote") {
            // "skull emoji": the words before it.
            bool done = false;
            std::vector<std::string> prev;
            for (const auto &w : b.words)
                prev.push_back(w.low);
            for (size_t n = std::min<size_t>(3, prev.size()); n >= 1 && !done; n--) {
                std::string code = emojiFor(prev, prev.size() - n, prev.size(), emoji);
                if (!code.empty()) {
                    size_t at = b.words[b.words.size() - n].at;
                    b.out.erase(at);
                    b.words.resize(b.words.size() - n);
                    Token e;
                    e.core = code;
                    e.trail = t[i].trail;
                    b.word(e);
                    done = true;
                }
            }
            // "emoji skull": the words after it.
            if (!done) {
                std::vector<std::string> next;
                for (size_t k = i + 1; k < t.size() && k <= i + 3; k++)
                    next.push_back(t[k].low);
                for (size_t n = next.size(); n >= 1 && !done; n--) {
                    std::string code = emojiFor(next, 0, n, emoji);
                    if (!code.empty()) {
                        Token e;
                        e.core = code;
                        e.trail = t[i + n].trail;
                        b.word(e);
                        i += n;
                        done = true;
                    }
                }
            }
            if (done) {
                i++;
                continue;
            }
        }
        b.word(t[i]);
        i++;
    }
    std::string out = b.out;
    while (!out.empty() && (out.back() == ' '))
        out.pop_back();
    // Casual: lowercase sentence starts, and no full stop at the end.
    if (style.casual) {
        bool start = true;
        for (size_t i = 0; i < out.size(); i++) {
            char c = out[i];
            if (start && std::isalpha((unsigned char)c)) {
                size_t e = i;
                while (e < out.size() && out[e] != ' ' && out[e] != '\n')
                    e++;
                std::string w = out.substr(i, e - i);
                if (!keepsCapital(w))
                    out[i] = (char)std::tolower((unsigned char)c);
                start = false;
            } else if (strchr(".!?\n", c)) {
                start = true;
            } else if (c != ' ' && c != '"' && c != '(') {
                start = false;
            }
        }
        if (out.size() >= 1 && out.back() == '.' && !(out.size() >= 2 && out[out.size() - 2] == '.'))
            out.pop_back();
    }
    d.text = out;
    return d;
}

}  // namespace speech
