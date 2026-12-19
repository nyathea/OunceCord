// SPDX-License-Identifier: MIT
#include "speech/models.h"

#include <algorithm>
#include <cstdio>
#include <sys/stat.h>

#include <openssl/evp.h>

#include "config.h"
#include "net/http.h"
#include "util/util.h"

namespace speech {

namespace {

constexpr const char *kModelsDir = "sdmc:/switch/OunceCord/models";
constexpr const char *kBaseUrl = "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/";

const ModelInfo kModels[] = {
    {"tiny.en", "Tiny (English, fastest)", "ggml-tiny.en-q5_1.bin", 32166155,
     "c77c5766f1cef09b6b7d47f21b546cbddd4157886b3b5d6d4f709e91e66c7c2b"},
    {"base.en", "Base (English)", "ggml-base.en-q5_1.bin", 59721011,
     "4baf70dd0d7c4247ba2b81fafd9c01005ac77c2f9ef064e00dcf195d0e2fdd2f"},
    {"small.en", "Small (English, more accurate)", "ggml-small.en-q5_1.bin", 190098681,
     "bfdff4894dcb76bbf647d56263ea2a96645423f1669176f4844a1bf8e478ad30"},
    {"base", "Base (any language)", "ggml-base-q5_1.bin", 59707625,
     "422f1ae452ade6f30a004d7e5c6a43195e4433bc370bf23fac9cc591f01a8898"},
    {"small", "Small (any language, more accurate)", "ggml-small-q5_1.bin", 190085487,
     "ae85e4a935d7a567bd102fe55afc16bb595bdb618e11b2fc7591bc08120411bb"},
};

bool splitUrl(const std::string &url, std::string &host, std::string &path)
{
    const std::string scheme = "https://";
    if (url.compare(0, scheme.size(), scheme) != 0)
        return false;
    size_t slash = url.find('/', scheme.size());
    host = url.substr(scheme.size(), slash == std::string::npos ? std::string::npos : slash - scheme.size());
    path = slash == std::string::npos ? "/" : url.substr(slash);
    return !host.empty();
}

std::string hex(const unsigned char *d, unsigned n)
{
    static const char *digits = "0123456789abcdef";
    std::string s;
    for (unsigned i = 0; i < n; i++) {
        s += digits[d[i] >> 4];
        s += digits[d[i] & 15];
    }
    return s;
}

}  // namespace

const ModelInfo *models(int &count)
{
    count = (int)(sizeof(kModels) / sizeof(kModels[0]));
    return kModels;
}

const ModelInfo *findModel(const std::string &id)
{
    for (const auto &m : kModels)
        if (id == m.id)
            return &m;
    return nullptr;
}

bool englishOnly(const ModelInfo &m) { return std::string(m.id).find(".en") != std::string::npos; }

const Language *languages(int &count)
{
    static const Language list[] = {
        {"auto", "Detect"},     {"en", "English"},   {"es", "Spanish"},  {"fr", "French"},    {"de", "German"},
        {"it", "Italian"},      {"pt", "Portuguese"}, {"nl", "Dutch"},   {"pl", "Polish"},    {"sv", "Swedish"},
        {"ru", "Russian"},      {"uk", "Ukrainian"}, {"tr", "Turkish"},  {"ar", "Arabic"},    {"hi", "Hindi"},
        {"ja", "Japanese"},     {"ko", "Korean"},    {"zh", "Chinese"},
    };
    count = (int)(sizeof(list) / sizeof(list[0]));
    return list;
}

const char *languageName(const std::string &code)
{
    int n = 0;
    const Language *l = languages(n);
    for (int i = 0; i < n; i++)
        if (code == l[i].code)
            return l[i].name;
    return "Detect";
}

std::string modelPath(const ModelInfo &m) { return std::string(kModelsDir) + "/" + m.file; }

bool modelPresent(const ModelInfo &m)
{
    struct stat st;
    return stat(modelPath(m).c_str(), &st) == 0 && (uint64_t)st.st_size == m.size;
}

ModelDownload::~ModelDownload() { cancel(); }

void ModelDownload::start(const ModelInfo &m)
{
    cancel();
    m_done = false;
    m_ok = false;
    m_cancel = false;
    m_received = 0;
    m_total = m.size;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_error.clear();
    }
    m_thread = std::thread(&ModelDownload::run, this, m);
}

void ModelDownload::cancel()
{
    m_cancel = true;
    if (m_thread.joinable())
        m_thread.join();
}

std::string ModelDownload::error() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_error;
}

void ModelDownload::run(ModelInfo m)
{
    auto fail = [&](const std::string &e) {
        logf("speech: download of %s failed: %s", m.file, e.c_str());
        std::lock_guard<std::mutex> lock(m_mutex);
        m_error = e;
    };
    mkdir(kModelsDir, 0777);
    const std::string path = modelPath(m), part = path + ".part";
    FILE *f = fopen(part.c_str(), "wb");
    if (!f) {
        fail("Couldn't write to the SD card.");
        m_done = true;
        return;
    }
    EVP_MD_CTX *md = EVP_MD_CTX_new();
    EVP_DigestInit_ex(md, EVP_sha256(), nullptr);
    uint64_t started = nowMs();
    bool written = true;
    // Hugging Face answers with a redirect to its file servers.
    std::string url = std::string(kBaseUrl) + m.file, error;
    HttpResponse res;
    for (int hop = 0; hop < 5; hop++) {
        std::string host, p;
        if (!splitUrl(url, host, p)) {
            error = "Bad download address.";
            break;
        }
        HttpClient http(host);
        res = http.stream(
            p, {{"User-Agent", "OunceCord"}},
            [&](const char *d, size_t n) {
                if (fwrite(d, 1, n, f) != n) {
                    written = false;
                    return false;
                }
                EVP_DigestUpdate(md, d, n);
                m_received += n;
                return !m_cancel.load();
            },
            [&] { return !m_cancel.load(); });
        if (res.status >= 300 && res.status < 400) {
            const std::string *loc = res.header("location");
            if (!loc) {
                error = "The download was redirected nowhere.";
                break;
            }
            url = loc->compare(0, 1, "/") == 0 ? "https://" + host + *loc : *loc;
            continue;
        }
        if (res.status != 200)
            error = m_cancel ? "Cancelled." : !written ? "The SD card is full."
                    : res.status ? "The download failed (HTTP " + std::to_string(res.status) + ")."
                                 : "The download failed (" + res.error + ").";
        break;
    }
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned dn = 0;
    EVP_DigestFinal_ex(md, digest, &dn);
    EVP_MD_CTX_free(md);
    if (fclose(f) != 0 && error.empty())
        error = "The SD card is full.";
    if (error.empty() && m_received != m.size)
        error = "The download stopped early.";
    if (error.empty() && hex(digest, dn) != m.sha256)
        error = "The downloaded model is damaged; try again.";
    if (error.empty()) {
        remove(path.c_str());
        if (rename(part.c_str(), path.c_str()) != 0)
            error = "Couldn't save the model on the SD card.";
    }
    if (!error.empty()) {
        remove(part.c_str());
        fail(error);
    } else {
        m_ok = true;
        uint64_t ms = std::max<uint64_t>(1, nowMs() - started);
        logf("speech: downloaded %s, %llu MB in %llu s", m.file, (unsigned long long)(m.size >> 20),
             (unsigned long long)(ms / 1000));
    }
    m_done = true;
}

}  // namespace speech
