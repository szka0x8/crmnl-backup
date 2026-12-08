#include "zip.hpp"

#include <miniz.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace fs = std::filesystem;

namespace zip
{
    static FILE* open(const fs::path& p, const char* mode)
    {
#ifdef _WIN32
        wchar_t wm[8] = {};
        for (int i = 0; mode[i] && i < 7; i++) wm[i] = static_cast<wchar_t>(mode[i]);
        return _wfopen(p.c_str(), wm);
#else
        return fopen(p.c_str(), mode);
#endif
    }

    static bool seek(FILE* f, uint64_t ofs)
    {
#ifdef _WIN32
        return _fseeki64(f, static_cast<long long>(ofs), SEEK_SET) == 0;
#else
        return fseeko(f, static_cast<off_t>(ofs), SEEK_SET) == 0;
#endif
    }

    static std::string utf8(const fs::path& p)
    {
        const std::u8string s = p.generic_u8string();
        return std::string(s.begin(), s.end());
    }

    static fs::path from_utf8(const char* s) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s))); }

    static bool stored(const fs::path& p)
    {
        static const char* exts[] = {".zip", ".7z", ".rar", ".gz", ".xz", ".jpg", ".jpeg", ".png", ".gif", ".webp", ".mp4", ".mkv",
                                     ".webm", ".mov", ".mp3", ".ogg", ".flac", ".m4a", ".opus", ".pdf", ".docx", ".xlsx", ".pptx"};
        std::string e = utf8(p.extension());
        std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return std::find(std::begin(exts), std::end(exts), e) != std::end(exts);
    }

    struct Source
    {
        FILE* f;
        uint64_t pos;
        const Progress* p;
    };

    static size_t read_cb(void* opaque, mz_uint64 ofs, void* buf, size_t n)
    {
        auto* s = static_cast<Source*>(opaque);
        if (ofs != s->pos)
        {
            if (!seek(s->f, ofs)) return 0;
            s->pos = ofs;
        }
        const size_t got = fread(buf, 1, n, s->f);
        s->pos += got;
        if (s->p->step) s->p->step(got);
        if (s->p->cancelled && s->p->cancelled()) return 0;
        return got;
    }

    struct Entry
    {
        fs::path disk;
        std::string name;
        bool dir;
        uint64_t size;
    };

    bool create(const fs::path& out, const fs::path& root, const std::vector<fs::path>& names, const Progress& p, std::string& err)
    {
        std::vector<Entry> entries;
        uint64_t total = 0;
        std::error_code ec;
        for (auto& n : names)
        {
            const fs::path top = root / n;
            if (fs::is_regular_file(top, ec))
            {
                const uint64_t sz = fs::file_size(top, ec);
                entries.push_back({top, utf8(n), false, sz});
                total += sz;
                continue;
            }
            if (!fs::is_directory(top, ec)) continue;
            entries.push_back({top, utf8(n) + "/", true, 0});
            for (fs::recursive_directory_iterator it(top, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec))
            {
                if (ec) break;
                const fs::path rel = it->path().lexically_relative(root);
                if (it->is_directory(ec)) entries.push_back({it->path(), utf8(rel) + "/", true, 0});
                else if (it->is_regular_file(ec))
                {
                    const uint64_t sz = it->file_size(ec);
                    entries.push_back({it->path(), utf8(rel), false, sz});
                    total += sz;
                }
            }
        }
        if (p.start) p.start(total);

        FILE* f = open(out, "wb");
        if (!f)
        {
            err = "can't create " + utf8(out);
            return false;
        }
        mz_zip_archive za{};
        if (!mz_zip_writer_init_cfile(&za, f, 0))
        {
            fclose(f);
            err = "can't start the zip";
            return false;
        }

        bool ok = true;
        const time_t now = time(nullptr);
        for (auto& e : entries)
        {
            if (p.cancelled && p.cancelled())
            {
                ok = false;
                err = "cancelled";
                break;
            }
            if (e.dir)
            {
                if (!mz_zip_writer_add_mem(&za, e.name.c_str(), nullptr, 0, MZ_NO_COMPRESSION))
                {
                    ok = false;
                    err = "can't add " + e.name;
                    break;
                }
                continue;
            }
            FILE* src = open(e.disk, "rb");
            if (!src)
            {
                ok = false;
                err = "can't read " + utf8(e.disk);
                break;
            }
            Source s{src, 0, &p};
            const mz_uint level = stored(e.disk) ? MZ_NO_COMPRESSION : MZ_BEST_SPEED;
            const bool added = mz_zip_writer_add_read_buf_callback(&za, e.name.c_str(), read_cb, &s, e.size, &now, nullptr, 0, level, nullptr, 0,
                                                                   nullptr, 0);
            fclose(src);
            if (!added)
            {
                ok = false;
                err = (p.cancelled && p.cancelled()) ? "cancelled" : "can't add " + e.name + " (" + mz_zip_get_error_string(mz_zip_get_last_error(&za)) + ")";
                break;
            }
        }

        if (ok && !mz_zip_writer_finalize_archive(&za))
        {
            ok = false;
            err = "can't finish the zip";
        }
        mz_zip_writer_end(&za);
        fclose(f);
        if (!ok) fs::remove(out, ec);
        return ok;
    }

    struct Sink
    {
        FILE* f;
        const Progress* p;
    };

    static size_t write_cb(void* opaque, mz_uint64, const void* buf, size_t n)
    {
        auto* s = static_cast<Sink*>(opaque);
        const size_t put = fwrite(buf, 1, n, s->f);
        if (s->p->step) s->p->step(put);
        if (s->p->cancelled && s->p->cancelled()) return 0;
        return put;
    }

    static bool safe(const fs::path& rel)
    {
        if (rel.empty() || rel.is_absolute() || rel.has_root_name()) return false;
        for (auto& part : rel)
            if (part == "..") return false;
        return true;
    }

    bool extract(const fs::path& zipfile, const fs::path& dest, const Progress& p, std::string& err)
    {
        FILE* f = open(zipfile, "rb");
        if (!f)
        {
            err = "can't open " + utf8(zipfile);
            return false;
        }
        mz_zip_archive za{};
        if (!mz_zip_reader_init_cfile(&za, f, 0, 0))
        {
            fclose(f);
            err = "not a zip or it's broken";
            return false;
        }

        const mz_uint count = mz_zip_reader_get_num_files(&za);
        uint64_t total = 0;
        for (mz_uint i = 0; i < count; i++)
        {
            mz_zip_archive_file_stat st;
            if (mz_zip_reader_file_stat(&za, i, &st)) total += st.m_uncomp_size;
        }
        if (p.start) p.start(total);

        bool ok = true;
        std::error_code ec;
        for (mz_uint i = 0; i < count && ok; i++)
        {
            if (p.cancelled && p.cancelled())
            {
                ok = false;
                err = "cancelled";
                break;
            }
            mz_zip_archive_file_stat st;
            if (!mz_zip_reader_file_stat(&za, i, &st)) continue;
            const fs::path rel = from_utf8(st.m_filename).lexically_normal();
            if (!safe(rel)) continue;
            const fs::path target = dest / rel;
            if (mz_zip_reader_is_file_a_directory(&za, i))
            {
                fs::create_directories(target, ec);
                continue;
            }
            fs::create_directories(target.parent_path(), ec);
            FILE* out = open(target, "wb");
            if (!out)
            {
                ok = false;
                err = "can't write " + utf8(target);
                break;
            }
            Sink s{out, &p};
            if (!mz_zip_reader_extract_to_callback(&za, i, write_cb, &s, 0))
            {
                ok = false;
                err = (p.cancelled && p.cancelled()) ? "cancelled" : "can't unpack " + std::string(st.m_filename);
            }
            fclose(out);
        }

        mz_zip_reader_end(&za);
        fclose(f);
        return ok;
    }
}
