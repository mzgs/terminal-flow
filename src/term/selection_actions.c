#include "selection_actions.h"
#include "aead_gcm.h"
#include "links.h"
#include "platform.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool ends_with_ci(const char *s, const char *suffix) {
    size_t slen = strlen(s);
    size_t suflen = strlen(suffix);
    if (slen < suflen) return false;
    const char *p = s + slen - suflen;
    for (size_t i = 0; i < suflen; ++i) {
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)suffix[i])) return false;
    }
    return true;
}

bool tf_shell_quote_posix(const char *s, char *out, size_t out_cap) {
    if (!s || !out || out_cap < 3) return false;
    size_t n = 0;
    out[n++] = '\'';
    for (const char *p = s; *p; ++p) {
        if (*p == '\'') {
            if (n + 4 >= out_cap) return false;
            out[n++] = '\'';
            out[n++] = '\\';
            out[n++] = '\'';
            out[n++] = '\'';
        } else {
            if (n + 1 >= out_cap) return false;
            out[n++] = *p;
        }
    }
    if (n + 2 > out_cap) return false;
    out[n++] = '\'';
    out[n] = '\0';
    return true;
}

static bool ps_quote(const char *s, char *out, size_t out_cap) {
    if (!s || !out || out_cap < 3) return false;
    size_t n = 0;
    out[n++] = '\'';
    for (const char *p = s; *p; ++p) {
        if (*p == '\'') {
            if (n + 2 >= out_cap) return false;
            out[n++] = '\'';
            out[n++] = '\'';
        } else {
            if (n + 1 >= out_cap) return false;
            out[n++] = *p;
        }
    }
    if (n + 2 > out_cap) return false;
    out[n++] = '\'';
    out[n] = '\0';
    return true;
}

/* Matches resources/scripts/archive-extract.sh (escaped for printf '%b' single-line shell invocation). */
static const char k_unix_archive_extract_script[] =
    "set -eu\\n"
    "archive=$1\\n"
    "kind=$2\\n"
    "case \"$kind\" in\\n"
    "    zip) tool=unzip ;;\\n"
    "    tar|file) tool=zstd ;;\\n"
    "    *) echo 'Unsupported archive type.' >&2; exit 1 ;;\\n"
    "esac\\n"
    "work=\\n"
    "trap 'if [ -n \"$work\" ]; then rm -rf -- \"$work\"; fi' 0\\n"
    "trap 'exit 1' HUP INT TERM\\n"
    "binary=$(command -v \"$tool\" || :)\\n"
    "if [ -z \"$binary\" ]; then\\n"
    "    bin=\"${3:-${HOME:?Could not locate your home directory}/.local/bin}\"\\n"
    "    binary=\"$bin/$tool\"\\n"
    "    if [ ! -x \"$binary\" ]; then\\n"
    "        manager=\\n"
    "        for candidate in apt-get dnf yum zypper apk pacman pkg brew; do\\n"
    "            if command -v \"$candidate\" >/dev/null; then manager=$candidate; break; fi\\n"
    "        done\\n"
    "        case \"$manager\" in\\n"
    "            brew) set -- brew install --force-bottle \"$tool\" ;;\\n"
    "            apt-get) set -- apt-get install -y \"$tool\" ;;\\n"
    "            dnf|yum) set -- \"$manager\" install -y \"$tool\" ;;\\n"
    "            zypper) set -- zypper --non-interactive install \"$tool\" ;;\\n"
    "            apk) set -- apk add \"$tool\" ;;\\n"
    "            pacman) set -- pacman -S --needed --noconfirm \"$tool\" ;;\\n"
    "            pkg) set -- pkg install -y \"$tool\" ;;\\n"
    "            *) printf 'No supported package manager found. Install %s and try again.\\n' \"$tool\" >&2; exit 1 ;;\\n"
    "        esac\\n"
    "        printf 'Installing %s with %s...\\n' \"$tool\" \"$manager\"\\n"
    "        if [ \"$manager\" = brew ] || [ \"$(id -u)\" = 0 ]; then\\n"
    "            \"$@\"\\n"
    "        else\\n"
    "            command -v sudo >/dev/null || { printf 'Installing %s requires sudo.\\n' \"$tool\" >&2; exit 1; }\\n"
    "            sudo \"$@\"\\n"
    "        fi\\n"
    "        binary=$(command -v \"$tool\" || :)\\n"
    "        [ -n \"$binary\" ] || { printf '%s was not found after installation.\\n' \"$tool\" >&2; exit 1; }\\n"
    "    fi\\n"
    "fi\\n"
    "if [ \"$kind\" = zip ]; then\\n"
    "    \"$binary\" \"$archive\"\\n"
    "elif [ \"$kind\" = tar ]; then\\n"
    "    work=$(mktemp -d \"${TMPDIR:-/tmp}/terminalflow-zstd.XXXXXX\")\\n"
    "    \"$binary\" -dc -- \"$archive\" > \"$work/archive.tar\"\\n"
    "    tar -xf \"$work/archive.tar\"\\n"
    "else\\n"
    "    \"$binary\" -dk -- \"$archive\"\\n"
    "fi";

/* Matches resources/scripts/zstd-extract.ps1 (base64-encoded into a single-line PowerShell invocation). */
static const char k_win_zstd_extract_script[] =
    "param([string]$Archive, [bool]$IsTar)\n"
    "$ErrorActionPreference = 'Stop'\n"
    "$work = $null\n"
    "try {\n"
    "    $command = Get-Command zstd.exe -CommandType Application -ErrorAction SilentlyContinue\n"
    "    $binary = if ($command) { $command.Source } else { Join-Path $env:LOCALAPPDATA 'TerminalFlow\\bin\\zstd.exe' }\n"
    "    if (!(Test-Path -LiteralPath $binary -PathType Leaf)) {\n"
    "        $bin = Split-Path -Parent $binary\n"
    "        New-Item -ItemType Directory -Force -Path $bin | Out-Null\n"
    "        $work = Join-Path $bin ('.zstd-install-' + [guid]::NewGuid())\n"
    "        New-Item -ItemType Directory -Path $work | Out-Null\n"
    "        $release = Invoke-RestMethod 'https://api.github.com/repos/facebook/zstd/releases/latest' -Headers @{ 'User-Agent' = 'TerminalFlow' } -TimeoutSec 120\n"
    "        $tag = $release.tag_name\n"
    "        if ($tag -notmatch '^v[0-9]+\\.[0-9]+\\.[0-9]+$') { throw 'Invalid Zstandard release version.' }\n"
    "        $bits = if ([Environment]::Is64BitOperatingSystem) { '64' } else { '32' }\n"
    "        $name = \"zstd-$tag-win$bits.zip\"\n"
    "        $asset = $release.assets | Where-Object { $_.name -eq $name } | Select-Object -First 1\n"
    "        $url = \"https://github.com/facebook/zstd/releases/download/$tag/$name\"\n"
    "        if (!$asset -or $asset.browser_download_url -ne $url) { throw 'This Zstandard release has no compatible Windows binary.' }\n"
    "        Write-Host \"Installing Zstandard $tag into $bin...\"\n"
    "        $zip = Join-Path $work 'download.zip'\n"
    "        Invoke-WebRequest $url -OutFile $zip -UseBasicParsing -TimeoutSec 120\n"
    "        if ($asset.digest) {\n"
    "            if ($asset.digest -notmatch '^sha256:([0-9a-fA-F]{64})$') { throw 'Invalid Zstandard checksum.' }\n"
    "            $expected = $Matches[1]\n"
    "            if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne $expected) { throw 'Zstandard checksum mismatch.' }\n"
    "        }\n"
    "        Expand-Archive -LiteralPath $zip -DestinationPath $work\n"
    "        $candidate = Join-Path $work \"zstd-$tag-win$bits\\zstd.exe\"\n"
    "        & $candidate --version\n"
    "        if ($LASTEXITCODE -ne 0) { throw 'The downloaded Zstandard binary could not run.' }\n"
    "        Move-Item -LiteralPath $candidate -Destination $binary -Force\n"
    "        Remove-Item -LiteralPath $work -Recurse -Force\n"
    "        $work = $null\n"
    "    }\n"
    "    if ($IsTar) {\n"
    "        $work = Join-Path ([IO.Path]::GetTempPath()) ('terminalflow-zstd-' + [guid]::NewGuid())\n"
    "        New-Item -ItemType Directory -Path $work | Out-Null\n"
    "        $tar = Join-Path $work 'archive.tar'\n"
    "        & $binary -dk -o $tar -- $Archive\n"
    "        if ($LASTEXITCODE -ne 0) { throw 'Zstandard decompression failed.' }\n"
    "        & tar -xf $tar\n"
    "    } else {\n"
    "        & $binary -dk -- $Archive\n"
    "    }\n"
    "    if ($LASTEXITCODE -ne 0) { throw 'Archive extraction failed.' }\n"
    "} finally {\n"
    "    if ($work) { Remove-Item -LiteralPath $work -Recurse -Force }\n"
    "}\n";

static int format_win_zstd_extract(const char *ps_quoted_path, bool is_tar,
                                   char *out, size_t out_cap) {
    char b64[4096];
    size_t b64_len = 0;
    if (!tf_base64_encode((const uint8_t *)k_win_zstd_extract_script,
                          sizeof(k_win_zstd_extract_script) - 1,
                          b64, sizeof b64, &b64_len)) {
        return -1;
    }
    return snprintf(out, out_cap,
                    "& ([scriptblock]::Create([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('%s')))) %s $%s",
                    b64, ps_quoted_path, is_tar ? "true" : "false");
}

bool tf_extract_archive_command(const char *path, bool is_unix, char *out, size_t out_cap) {
    if (!path || !path[0] || !out || out_cap == 0) return false;
    char quoted[2048];
    if (is_unix) {
        if (!tf_shell_quote_posix(path, quoted, sizeof quoted)) return false;
    } else {
        if (!ps_quote(path, quoted, sizeof quoted)) return false;
    }

    int n = -1;
    if (ends_with_ci(path, ".tar.zst") || ends_with_ci(path, ".tzst")) {
        if (is_unix) {
            char sq_script[4096];
            if (!tf_shell_quote_posix(k_unix_archive_extract_script, sq_script, sizeof sq_script)) return false;
            n = snprintf(out, out_cap, "sh -c \"$(printf '%%b' %s)\" -- %s tar", sq_script, quoted);
        } else {
            n = format_win_zstd_extract(quoted, true, out, out_cap);
        }
    } else if (ends_with_ci(path, ".zst")) {
        if (is_unix) {
            char sq_script[4096];
            if (!tf_shell_quote_posix(k_unix_archive_extract_script, sq_script, sizeof sq_script)) return false;
            n = snprintf(out, out_cap, "sh -c \"$(printf '%%b' %s)\" -- %s file", sq_script, quoted);
        } else {
            n = format_win_zstd_extract(quoted, false, out, out_cap);
        }
    } else if (ends_with_ci(path, ".tar.gz") || ends_with_ci(path, ".tar.bz2") ||
               ends_with_ci(path, ".tar.xz") || ends_with_ci(path, ".tgz") ||
               ends_with_ci(path, ".tbz2") || ends_with_ci(path, ".txz") ||
               ends_with_ci(path, ".targz") || ends_with_ci(path, ".tar")) {
        n = snprintf(out, out_cap, "tar -xf %s", quoted);
    } else if (ends_with_ci(path, ".zip")) {
        if (is_unix) {
            char sq_script[4096];
            if (!tf_shell_quote_posix(k_unix_archive_extract_script, sq_script, sizeof sq_script)) return false;
            n = snprintf(out, out_cap, "sh -c \"$(printf '%%b' %s)\" -- %s zip", sq_script, quoted);
        } else {
            n = snprintf(out, out_cap, "Expand-Archive -LiteralPath %s -DestinationPath .", quoted);
        }
    } else if (is_unix && ends_with_ci(path, ".gz")) {
        n = snprintf(out, out_cap, "gzip -dk %s", quoted);
    } else if (is_unix && ends_with_ci(path, ".bz2")) {
        n = snprintf(out, out_cap, "bzip2 -dk %s", quoted);
    } else if (is_unix && ends_with_ci(path, ".xz")) {
        n = snprintf(out, out_cap, "xz -dk %s", quoted);
    } else {
        return false;
    }
    return n > 0 && (size_t)n < out_cap;
}

bool tf_run_script_command(const char *path, bool is_unix, char *out, size_t out_cap) {
    if (!is_unix || !path || !path[0] || !out || out_cap == 0) return false;
    size_t len = strlen(path);
    if (path[len - 1] == '/') return false;
    for (size_t i = 0; i < len; ++i) {
        if ((unsigned char)path[i] < 0x20 || (unsigned char)path[i] == 0x7f) return false;
    }
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (!base[0] || strcmp(base, ".") == 0 || strcmp(base, "..") == 0) return false;

    bool runnable = ends_with_ci(base, ".sh") || (strchr(base, '.') == NULL);
    if (!runnable) return false;

    /* Prefix relative bare filenames with ./ so the shell runs them from CWD. */
    char exec_path[2048];
    if (strchr(path, '/') == NULL) {
        int en = snprintf(exec_path, sizeof exec_path, "./%s", path);
        if (en <= 0 || (size_t)en >= sizeof exec_path) return false;
    } else {
        int en = snprintf(exec_path, sizeof exec_path, "%s", path);
        if (en <= 0 || (size_t)en >= sizeof exec_path) return false;
    }

    char quoted[2048];
    if (!tf_shell_quote_posix(exec_path, quoted, sizeof quoted)) return false;
    int n = snprintf(out, out_cap, "chmod +x %s && %s", quoted, quoted);
    return n > 0 && (size_t)n < out_cap;
}

bool tf_google_search_url(const char *selection, char *out, size_t out_cap) {
    if (!selection || !out || out_cap < 40) return false;
    while (*selection && isspace((unsigned char)*selection)) selection++;
    size_t len = strlen(selection);
    while (len > 0 && isspace((unsigned char)selection[len - 1])) len--;
    if (len == 0) return false;

    static const char prefix[] = "https://www.google.com/search?q=";
    size_t o = sizeof(prefix) - 1;
    if (o >= out_cap) return false;
    memcpy(out, prefix, o);

    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)selection[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            if (o + 2 > out_cap) return false;
            out[o++] = (char)c;
        } else if (c == ' ') {
            if (o + 2 > out_cap) return false;
            out[o++] = '+';
        } else {
            if (o + 4 > out_cap) return false;
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 0x0f];
        }
    }
    out[o] = '\0';
    return true;
}

bool tf_resolve_selected_path(const char *selection, const char *cwd, bool is_ssh,
                              char *out, size_t out_cap) {
    char cleaned[1024];
    if (!tf_selected_path_clean(selection, cleaned, sizeof cleaned)) return false;
    if (is_ssh) {
        if (cleaned[0] == '/') {
            int n = snprintf(out, out_cap, "%s", cleaned);
            return n > 0 && (size_t)n < out_cap;
        }
        if (!cwd || cwd[0] != '/') return false;
        size_t clen = strlen(cwd);
        const char *sep = (clen > 0 && cwd[clen - 1] == '/') ? "" : "/";
        int n = snprintf(out, out_cap, "%s%s%s", cwd, sep, cleaned);
        return n > 0 && (size_t)n < out_cap;
    }

    char expanded[1024];
    if (!app_expand_tilde(cleaned, expanded, sizeof expanded)) return false;
    bool is_abs = expanded[0] == '/' ||
                  (isalpha((unsigned char)expanded[0]) && expanded[1] == ':' &&
                   (expanded[2] == '\\' || expanded[2] == '/'));
    if (is_abs) {
        int n = snprintf(out, out_cap, "%s", expanded);
        return n > 0 && (size_t)n < out_cap;
    }
    char base[1024];
    if (cwd && cwd[0]) {
        snprintf(base, sizeof base, "%s", cwd);
    } else if (!app_home_dir(base, sizeof base)) {
        return false;
    }
    size_t blen = strlen(base);
    const char *sep = (blen > 0 && (base[blen - 1] == '/' || base[blen - 1] == '\\')) ? "" : "/";
    int n = snprintf(out, out_cap, "%s%s%s", base, sep, expanded);
    return n > 0 && (size_t)n < out_cap;
}
