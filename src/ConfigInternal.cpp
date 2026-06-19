// Modern, in-process replacement for the original Borland C++ Builder (BCB)
// Config.dll.
//
// Goals:
//  - Preserve the existing INI-style .cfg format.
//  - Avoid any external DLL dependency.
//  - Add DPI-aware scaling for font metrics and pixel-based spacing.

#include "ConfigInternal.h"
#include "DpiUtil.h"

#include "resource.h"

#include "ConfigMessages.h"

#include "zsMatrix/zsMatrix.h"

#include <commctrl.h>
#include <prsht.h>
#include <commdlg.h>

// NOTE: The Apply button control ID used by the system property sheet dialog
// is 0x3021. This value is widely relied upon, but it is not consistently
// exposed as a public constant in all SDK/header combinations.
// (Some environments provide it, others do not.)
#ifndef ID_APPLY_NOW
#define ID_APPLY_NOW 0x3021
#endif

#include <shellapi.h>
#include <string>
#include <vector>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <cctype>

static std::basic_string<TCHAR> Trim(const std::basic_string<TCHAR>& s)
{
    size_t start = 0;
    while(start < s.size() && _istspace(static_cast<unsigned short>(s[start]))) ++start;
    size_t end = s.size();
    while(end > start && _istspace(static_cast<unsigned short>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

static bool TryParseInt(const std::basic_string<TCHAR>& s, int& out)
{
    const auto t = Trim(s);
    if(t.empty()) return false;

    TCHAR* endPtr = nullptr;
    long val = _tcstol(t.c_str(), &endPtr, 0);
    if(endPtr == t.c_str()) return false;
    out = static_cast<int>(val);
    return true;
}

static bool TryParseFloat(const std::basic_string<TCHAR>& s, float& out)
{
    const auto t = Trim(s);
    if(t.empty()) return false;

    TCHAR* endPtr = nullptr;
    double val = _tcstod(t.c_str(), &endPtr);
    if(endPtr == t.c_str()) return false;
    out = static_cast<float>(val);
    return true;
}

static std::basic_string<TCHAR> ReadIniString(const TCHAR* file, const TCHAR* section, const TCHAR* key, const TCHAR* def = _T(""))
{
    DWORD size = 256;
    std::vector<TCHAR> buf;

    for(;;)
    {
        buf.assign(size, 0);
        DWORD copied = GetPrivateProfileString(section, key, def, buf.data(), size, file);
        if(copied < size - 1)
        {
            return std::basic_string<TCHAR>(buf.data());
        }
        size *= 2;
        if(size > 64 * 1024)
        {
            return std::basic_string<TCHAR>(def);
        }
    }
}

static int ReadIniInt(const TCHAR* file, const TCHAR* section, const TCHAR* key, int def)
{
    return static_cast<int>(GetPrivateProfileInt(section, key, def, file));
}

static bool ParseColorRGBA(const std::basic_string<TCHAR>& s, BYTE& r, BYTE& g, BYTE& b, BYTE& a)
{
    auto t = Trim(s);
    if(t.empty()) return false;

    if(t.front() == _T('{') && t.back() == _T('}'))
    {
        t = t.substr(1, t.size() - 2);
    }

    // Friendly prefixes.
    if(!t.empty() && t.front() == _T('#'))
        t = t.substr(1);
    if(t.size() >= 2 && t[0] == _T('0') && (t[1] == _T('x') || t[1] == _T('X')))
        t = t.substr(2);

    // Hex shorthand
    if(t.size() == 6 || t.size() == 8)
    {
        bool allHex = true;
        for(TCHAR ch : t)
        {
            if(!_istxdigit(static_cast<unsigned short>(ch))) { allHex = false; break; }
        }
        if(allHex)
        {
            unsigned long v = _tcstoul(t.c_str(), nullptr, 16);
            if(t.size() == 6)
            {
                r = static_cast<BYTE>((v >> 16) & 0xFF);
                g = static_cast<BYTE>((v >> 8) & 0xFF);
                b = static_cast<BYTE>((v) & 0xFF);
                a = 255;
                return true;
            }
            else
            {
                a = static_cast<BYTE>((v >> 24) & 0xFF);
                r = static_cast<BYTE>((v >> 16) & 0xFF);
                g = static_cast<BYTE>((v >> 8) & 0xFF);
                b = static_cast<BYTE>((v) & 0xFF);
                return true;
            }
        }
    }

    // CSV
    std::vector<int> parts;
    {
        std::basic_stringstream<TCHAR> ss(t);
        std::basic_string<TCHAR> item;
        while(std::getline(ss, item, _T(',')))
        {
            int v = 0;
            if(!TryParseInt(item, v)) return false;
            parts.push_back(v);
        }
    }

    if(parts.size() == 3 || parts.size() == 4)
    {
        r = static_cast<BYTE>(std::clamp(parts[0], 0, 255));
        g = static_cast<BYTE>(std::clamp(parts[1], 0, 255));
        b = static_cast<BYTE>(std::clamp(parts[2], 0, 255));
        a = static_cast<BYTE>(parts.size() == 4 ? std::clamp(parts[3], 0, 255) : 255);
        return true;
    }

    return false;
}

static std::basic_string<TCHAR> FormatColorRGBA(BYTE r, BYTE g, BYTE b, BYTE a)
{
    TCHAR buf[64] = {0};
    _stprintf_s(buf, _T("{%u,%u,%u,%u}"), (unsigned)r, (unsigned)g, (unsigned)b, (unsigned)a);
    return std::basic_string<TCHAR>(buf);
}

static DWORD ParsePriorityClass(const std::basic_string<TCHAR>& s, DWORD def)
{
    auto t = Trim(s);
    std::transform(t.begin(), t.end(), t.begin(), [](TCHAR c){ return (TCHAR)_totupper((unsigned short)c); });

    if(t == _T("IDLE_PRIORITY_CLASS")) return IDLE_PRIORITY_CLASS;
    if(t == _T("BELOW_NORMAL_PRIORITY_CLASS")) return BELOW_NORMAL_PRIORITY_CLASS;
    if(t == _T("NORMAL_PRIORITY_CLASS")) return NORMAL_PRIORITY_CLASS;
    if(t == _T("ABOVE_NORMAL_PRIORITY_CLASS")) return ABOVE_NORMAL_PRIORITY_CLASS;
    if(t == _T("HIGH_PRIORITY_CLASS")) return HIGH_PRIORITY_CLASS;
    if(t == _T("REALTIME_PRIORITY_CLASS")) return REALTIME_PRIORITY_CLASS;

    int asInt = 0;
    if(TryParseInt(t, asInt)) return static_cast<DWORD>(asInt);

    return def;
}

static std::basic_string<TCHAR> FormatPriorityClass(DWORD pc)
{
    switch(pc)
    {
        case IDLE_PRIORITY_CLASS: return _T("IDLE_PRIORITY_CLASS");
        case BELOW_NORMAL_PRIORITY_CLASS: return _T("BELOW_NORMAL_PRIORITY_CLASS");
        case NORMAL_PRIORITY_CLASS: return _T("NORMAL_PRIORITY_CLASS");
        case ABOVE_NORMAL_PRIORITY_CLASS: return _T("ABOVE_NORMAL_PRIORITY_CLASS");
        case HIGH_PRIORITY_CLASS: return _T("HIGH_PRIORITY_CLASS");
        case REALTIME_PRIORITY_CLASS: return _T("REALTIME_PRIORITY_CLASS");
        default: break;
    }
    TCHAR buf[32] = {0};
    _stprintf_s(buf, _T("%u"), (unsigned)pc);
    return std::basic_string<TCHAR>(buf);
}

static bool ParseBGMode(const std::basic_string<TCHAR>& s, TBGMode& out)
{
    auto t = Trim(s);
    std::transform(t.begin(), t.end(), t.begin(), [](TCHAR c){ return (TCHAR)_totlower((unsigned short)c); });

    if(t == _T("bgmodebitmap")) { out = bgmodeBitmap; return true; }
    if(t == _T("bgmodecolor")) { out = bgmodeColor; return true; }

    int v = 0;
    if(TryParseInt(t, v))
    {
        out = (v == 0) ? bgmodeBitmap : bgmodeColor;
        return true;
    }

    return false;
}

static std::basic_string<TCHAR> FormatBGMode(TBGMode m)
{
    switch(m)
    {
        case bgmodeBitmap: return _T("bgmodeBitmap");
        case bgmodeColor: return _T("bgmodeColor");
        default: return _T("bgmodeBitmap");
    }
}

static bool ParseBlendMode(const std::basic_string<TCHAR>& s, TBlendMode& out)
{
    auto t = Trim(s);
    std::transform(t.begin(), t.end(), t.begin(), [](TCHAR c){ return (TCHAR)_totlower((unsigned short)c); });

    if(t == _T("blendmodexor")) { out = blendmodeXOR; return true; }
    if(t == _T("blendmodeand")) { out = blendmodeAND; return true; }
    if(t == _T("blendmodeor")) { out = blendmodeOR; return true; }

    int v = 0;
    if(TryParseInt(t, v))
    {
        if(v == 0) out = blendmodeXOR;
        else if(v == 1) out = blendmodeAND;
        else out = blendmodeOR;
        return true;
    }

    return false;
}

static std::basic_string<TCHAR> FormatBlendMode(TBlendMode m)
{
    switch(m)
    {
        case blendmodeXOR: return _T("blendmodeXOR");
        case blendmodeAND: return _T("blendmodeAND");
        case blendmodeOR: return _T("blendmodeOR");
        default: return _T("blendmodeOR");
    }
}

static std::basic_string<TCHAR> FormatInt(int v)
{
    TCHAR buf[64] = {0};
    _stprintf_s(buf, _T("%d"), v);
    return std::basic_string<TCHAR>(buf);
}

// Forward declarations for helpers implemented later in this translation unit.
static int ReadIniInt(const TCHAR* file, const TCHAR* section, const TCHAR* key, int defValue);
static std::basic_string<TCHAR> ReadIniString(const TCHAR* file, const TCHAR* section, const TCHAR* key, const TCHAR* defValue);
static bool ParseColorRGBA(const std::basic_string<TCHAR>& s, BYTE& r, BYTE& g, BYTE& b, BYTE& a);
static std::basic_string<TCHAR> FormatColorRGBA(BYTE r, BYTE g, BYTE b, BYTE a);
static void ParseCharSetList(const std::basic_string<TCHAR>& s, std::vector<TCHAR>& outChars);
static std::basic_string<TCHAR> FormatCharSetList(const IzsMatrix* m);
static void ParseSpecialStrings(const std::basic_string<TCHAR>& s, std::vector<std::basic_string<TCHAR>>& out);
static std::basic_string<TCHAR> FormatSpecialStrings(const IzsMatrix* m);

static std::basic_string<TCHAR> GetDlgItemTextString(HWND hDlg, int id)
{
    HWND h = GetDlgItem(hDlg, id);
    if(!h) return {};

    int len = GetWindowTextLength(h);
    if(len <= 0) return {};

    std::vector<TCHAR> buf((size_t)len + 1, 0);
    GetWindowText(h, buf.data(), len + 1);
    return std::basic_string<TCHAR>(buf.data());
}

static void SetDlgItemIntSigned(HWND hDlg, int id, int value)
{
    SetDlgItemText(hDlg, id, FormatInt(value).c_str());
}

static bool GetDlgItemIntSigned(HWND hDlg, int id, int& out)
{
    const auto s = GetDlgItemTextString(hDlg, id);
    return TryParseInt(s, out);
}

static std::basic_string<TCHAR> ReplaceAll(std::basic_string<TCHAR> s, const std::basic_string<TCHAR>& from, const std::basic_string<TCHAR>& to)
{
    if(from.empty()) return s;
    size_t pos = 0;
    while((pos = s.find(from, pos)) != std::basic_string<TCHAR>::npos)
    {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

static void ReplaceCharsInPlace(std::basic_string<TCHAR>& s, TCHAR from, TCHAR to)
{
    for(auto& ch : s)
    {
        if(ch == from) ch = to;
    }
}

static std::basic_string<TCHAR> FormatFontSummary(const LOGFONT& lf, UINT dpi)
{
    int px = lf.lfHeight;
    int pt = 0;
    if(px != 0 && dpi != 0)
    {
        pt = MulDiv(abs(px), 72, (int)dpi);
    }

    std::basic_string<TCHAR> s;
    s += lf.lfFaceName;
    if(pt > 0)
    {
        s += _T("\r\n");
        s += FormatInt(pt);
        s += _T("pt");
    }
    else
    {
        s += _T("\r\n");
        s += _T("(size: ");
        s += FormatInt(px);
        s += _T(")");
    }

    s += _T("  weight ");
    s += FormatInt(lf.lfWeight);

    if(lf.lfItalic) s += _T("  italic");
    if(lf.lfUnderline) s += _T("  underline");
    if(lf.lfStrikeOut) s += _T("  strike");
    return s;
}

static bool ShowPickColorDialog(HWND owner, COLORREF initial, COLORREF& out)
{
    static COLORREF s_custom[16] = {};
    CHOOSECOLOR cc = {};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = owner;
    cc.rgbResult = initial;
    cc.lpCustColors = s_custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if(ChooseColor(&cc) == FALSE)
        return false;
    out = cc.rgbResult;
    return true;
}

static bool ShowPickFontDialog(HWND owner, LOGFONT& lf)
{
    CHOOSEFONT cf = {};
    cf.lStructSize = sizeof(cf);
    cf.hwndOwner = owner;
    cf.lpLogFont = &lf;
    cf.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT;
    return ChooseFont(&cf) != FALSE;
}

struct ZM_ConfigUiModel
{
    zsMatrix matrix;
    unsigned int refreshTime = 50;
    DWORD priorityClass = IDLE_PRIORITY_CLASS;
    UINT currentDpi = 96;
    HWND owner = NULL;
    UINT msgApplyConfig = 0;
    bool appliedOnce = false;
    std::basic_string<TCHAR> configFilePath;
};

static void SetHelpText(HWND hDlg, int helpId, const TCHAR* text)
{
    SetDlgItemText(hDlg, helpId, text ? text : _T(""));
}

static void ShowParseError(HWND owner, const TCHAR* fieldName)
{
    std::basic_string<TCHAR> msg = _T("Invalid value for ");
    msg += fieldName ? fieldName : _T("field");
    msg += _T(".\n\nPlease enter a valid value and try again.");
    MessageBox(owner, msg.c_str(), _T("ZMatrix Configuration"), MB_OK | MB_ICONWARNING | MB_TOPMOST);
}

static void ShowWarning(HWND owner, const TCHAR* msg)
{
    MessageBox(owner, msg ? msg : _T(""), _T("ZMatrix Configuration"), MB_OK | MB_ICONWARNING | MB_TOPMOST);
}

static void MarkPageChanged(HWND hDlg)
{
    HWND sheet = GetParent(hDlg);
    if(sheet)
        PropSheet_Changed(sheet, hDlg);
}

static INT_PTR CALLBACK ZM_FontAdvancedDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    LOGFONT* lf = reinterpret_cast<LOGFONT*>(GetWindowLongPtr(hDlg, GWLP_USERDATA));
    switch(msg)
    {
        case WM_INITDIALOG:
        {
            SetWindowLongPtr(hDlg, GWLP_USERDATA, (LONG_PTR)lParam);
            lf = reinterpret_cast<LOGFONT*>(lParam);
            if(lf)
            {
                SetDlgItemText(hDlg, IDC_ZM_FA_NAME, lf->lfFaceName);
                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_HEIGHT, lf->lfHeight);
                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_WIDTH, lf->lfWidth);
                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_ESCAPEMENT, lf->lfEscapement);
                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_ORIENTATION, lf->lfOrientation);
                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_WEIGHT, lf->lfWeight);

                CheckDlgButton(hDlg, IDC_ZM_FA_ITALIC, lf->lfItalic ? BST_CHECKED : BST_UNCHECKED);
                CheckDlgButton(hDlg, IDC_ZM_FA_UNDERLINE, lf->lfUnderline ? BST_CHECKED : BST_UNCHECKED);
                CheckDlgButton(hDlg, IDC_ZM_FA_STRIKEOUT, lf->lfStrikeOut ? BST_CHECKED : BST_UNCHECKED);

                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_CHARSET, (int)lf->lfCharSet);
                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_OUTPREC, (int)lf->lfOutPrecision);
                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_CLIPPREC, (int)lf->lfClipPrecision);
                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_QUALITY, (int)lf->lfQuality);
                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_PITCH, (int)(lf->lfPitchAndFamily & 0x03));
                SetDlgItemIntSigned(hDlg, IDC_ZM_FA_FAMILY, (int)(lf->lfPitchAndFamily & 0xF0));
            }

            SetHelpText(hDlg, IDC_ZM_FA_HELP,
                        _T("Advanced Win32 font fields (LOGFONT). Most users should rely on 'Choose...' and leave these alone."));
            return TRUE;
        }

        case WM_COMMAND:
        {
            const int id = LOWORD(wParam);
            const int code = HIWORD(wParam);
            if(id == IDC_ZM_FA_CHOOSE_FONT && code == BN_CLICKED)
            {
                if(!lf) return TRUE;
                LOGFONT tmp = *lf;
                if(ShowPickFontDialog(hDlg, tmp))
                {
                    *lf = tmp;
                    SetDlgItemText(hDlg, IDC_ZM_FA_NAME, lf->lfFaceName);
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_HEIGHT, lf->lfHeight);
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_WIDTH, lf->lfWidth);
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_ESCAPEMENT, lf->lfEscapement);
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_ORIENTATION, lf->lfOrientation);
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_WEIGHT, lf->lfWeight);
                    CheckDlgButton(hDlg, IDC_ZM_FA_ITALIC, lf->lfItalic ? BST_CHECKED : BST_UNCHECKED);
                    CheckDlgButton(hDlg, IDC_ZM_FA_UNDERLINE, lf->lfUnderline ? BST_CHECKED : BST_UNCHECKED);
                    CheckDlgButton(hDlg, IDC_ZM_FA_STRIKEOUT, lf->lfStrikeOut ? BST_CHECKED : BST_UNCHECKED);
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_CHARSET, (int)lf->lfCharSet);
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_OUTPREC, (int)lf->lfOutPrecision);
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_CLIPPREC, (int)lf->lfClipPrecision);
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_QUALITY, (int)lf->lfQuality);
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_PITCH, (int)(lf->lfPitchAndFamily & 0x03));
                    SetDlgItemIntSigned(hDlg, IDC_ZM_FA_FAMILY, (int)(lf->lfPitchAndFamily & 0xF0));
                }
                return TRUE;
            }

            if(id == IDOK && code == BN_CLICKED)
            {
                if(!lf)
                {
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
                }

                LOGFONT out = *lf;
                {
                    auto name = GetDlgItemTextString(hDlg, IDC_ZM_FA_NAME);
                    name = Trim(name);
                    if(!name.empty())
                    {
                        _tcsncpy_s(out.lfFaceName, LF_FACESIZE, name.c_str(), _TRUNCATE);
                    }
                }

                int v = 0;
                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_HEIGHT, v)) { ShowParseError(hDlg, _T("FontHeight")); return TRUE; }
                out.lfHeight = v;
                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_WIDTH, v)) { ShowParseError(hDlg, _T("FontWidth")); return TRUE; }
                out.lfWidth = v;
                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_ESCAPEMENT, v)) { ShowParseError(hDlg, _T("FontEscapement")); return TRUE; }
                out.lfEscapement = v;
                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_ORIENTATION, v)) { ShowParseError(hDlg, _T("FontOrientation")); return TRUE; }
                out.lfOrientation = v;
                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_WEIGHT, v)) { ShowParseError(hDlg, _T("FontWeight")); return TRUE; }
                out.lfWeight = v;

                out.lfItalic = (BYTE)(IsDlgButtonChecked(hDlg, IDC_ZM_FA_ITALIC) == BST_CHECKED ? 1 : 0);
                out.lfUnderline = (BYTE)(IsDlgButtonChecked(hDlg, IDC_ZM_FA_UNDERLINE) == BST_CHECKED ? 1 : 0);
                out.lfStrikeOut = (BYTE)(IsDlgButtonChecked(hDlg, IDC_ZM_FA_STRIKEOUT) == BST_CHECKED ? 1 : 0);

                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_CHARSET, v)) { ShowParseError(hDlg, _T("FontCharSet")); return TRUE; }
                out.lfCharSet = (BYTE)std::clamp(v, 0, 255);
                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_OUTPREC, v)) { ShowParseError(hDlg, _T("FontOutPrecision")); return TRUE; }
                out.lfOutPrecision = (BYTE)std::clamp(v, 0, 255);
                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_CLIPPREC, v)) { ShowParseError(hDlg, _T("FontClipPrecision")); return TRUE; }
                out.lfClipPrecision = (BYTE)std::clamp(v, 0, 255);
                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_QUALITY, v)) { ShowParseError(hDlg, _T("FontQuality")); return TRUE; }
                out.lfQuality = (BYTE)std::clamp(v, 0, 255);

                int pitch = 0;
                int fam = 0;
                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_PITCH, pitch)) { ShowParseError(hDlg, _T("FontPitch")); return TRUE; }
                if(!GetDlgItemIntSigned(hDlg, IDC_ZM_FA_FAMILY, fam)) { ShowParseError(hDlg, _T("FontFamily")); return TRUE; }
                pitch = std::clamp(pitch, 0, 3);
                fam = std::clamp(fam, 0, 0xFF) & 0xF0;
                out.lfPitchAndFamily = (BYTE)((pitch & 0x03) | (fam & 0xF0));

                *lf = out;
                EndDialog(hDlg, IDOK);
                return TRUE;
            }

            if(id == IDCANCEL && code == BN_CLICKED)
            {
                EndDialog(hDlg, IDCANCEL);
                return TRUE;
            }

            // Focus-based help
            if(code == EN_SETFOCUS || code == BN_SETFOCUS)
            {
                switch(id)
                {
                    case IDC_ZM_FA_NAME: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontName: Face name (LOGFONT.lfFaceName).")); break;
                    case IDC_ZM_FA_HEIGHT: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontHeight: Logical font height (negative values specify character height).")); break;
                    case IDC_ZM_FA_WIDTH: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontWidth: Average character width (0 lets GDI choose).")); break;
                    case IDC_ZM_FA_ESCAPEMENT: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontEscapement: Text angle (in tenths of degrees).")); break;
                    case IDC_ZM_FA_ORIENTATION: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontOrientation: Baseline angle (in tenths of degrees).")); break;
                    case IDC_ZM_FA_WEIGHT: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontWeight: 0..1000 (400 normal, 700 bold).")); break;
                    case IDC_ZM_FA_ITALIC: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontItalic: Italic style.")); break;
                    case IDC_ZM_FA_UNDERLINE: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontUnderline: Underlined style.")); break;
                    case IDC_ZM_FA_STRIKEOUT: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontStrikeOut: Strikethrough style.")); break;
                    case IDC_ZM_FA_CHARSET: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontCharSet: GDI character set (advanced).")); break;
                    case IDC_ZM_FA_OUTPREC: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontOutPrecision: Output precision (advanced).")); break;
                    case IDC_ZM_FA_CLIPPREC: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontClipPrecision: Clipping precision (advanced).")); break;
                    case IDC_ZM_FA_QUALITY: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontQuality: Rendering quality (advanced).")); break;
                    case IDC_ZM_FA_PITCH: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontPitch: 0=default, 1=fixed, 2=variable.")); break;
                    case IDC_ZM_FA_FAMILY: SetHelpText(hDlg, IDC_ZM_FA_HELP, _T("FontFamily: e.g. 0x00 don't care, 0x30 modern.")); break;
                    default: break;
                }
            }

            return FALSE;
        }
    }
    return FALSE;
}

static void General_UpdateProbLabel(HWND hDlg)
{
    HWND hTrack = GetDlgItem(hDlg, IDC_ZM_G_SPECIAL_PROB_SLIDER);
    if(!hTrack) return;
    int pos = (int)SendMessage(hTrack, TBM_GETPOS, 0, 0);
    pos = std::clamp(pos, 0, 100);
    std::basic_string<TCHAR> s = FormatInt(pos);
    s += _T("%");
    SetDlgItemText(hDlg, IDC_ZM_G_SPECIAL_PROB_LABEL, s.c_str());
}

static void General_SetHelpForControl(HWND hDlg, int ctrlId)
{
    switch(ctrlId)
    {
        case IDC_ZM_G_MAXSTREAM:
            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("MaxStream: Maximum number of concurrent streams (more streams = denser, more CPU/GPU)."));
            break;
        case IDC_ZM_G_SPEEDVAR:
            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("SpeedVariance: Adds randomness to stream speeds (higher = more variation)."));
            break;
        case IDC_ZM_G_REFRESHTIME:
            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("RefreshTime: Milliseconds between frame updates (lower = smoother, more CPU)."));
            break;
        case IDC_ZM_G_PRIORITY:
            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("PriorityClass: Process priority. Avoid REALTIME unless you like living dangerously."));
            break;
        case IDC_ZM_G_MONO_CLEANUP:
            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("MonotonousCleanupEnabled: Deterministic cleanup behavior (can look more uniform)."));
            break;
        case IDC_ZM_G_BACKTRACE:
            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("BackTrace: Length of the fading tail (DPI-scaled)."));
            break;
        case IDC_ZM_G_RAND_CLEANUP:
            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("RandomizedCleanupEnabled: Random cleanup behavior (more chaotic / organic)."));
            break;
        case IDC_ZM_G_LEADING:
            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("Leading: Vertical spacing between characters (DPI-scaled)."));
            break;
        case IDC_ZM_G_SPACEPAD:
            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("SpacePad: Horizontal spacing between streams (DPI-scaled)."));
            break;
        case IDC_ZM_G_SPECIAL_PROB_SLIDER:
            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("SpecialStringStreamProbability: Chance that a stream shows a special string."));
            break;
        default:
            break;
    }
}

static INT_PTR CALLBACK ZM_GeneralPageProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* model = reinterpret_cast<ZM_ConfigUiModel*>(GetWindowLongPtr(hDlg, GWLP_USERDATA));
    switch(msg)
    {
        case WM_INITDIALOG:
        {
            auto* psp = reinterpret_cast<PROPSHEETPAGE*>(lParam);
            model = reinterpret_cast<ZM_ConfigUiModel*>(psp ? psp->lParam : 0);
            SetWindowLongPtr(hDlg, GWLP_USERDATA, (LONG_PTR)model);
            if(!model) return TRUE;

            // Display internal file metadata (read-only).
            const auto ver = ReadIniString(model->configFilePath.c_str(), _T("General"), _T("ConfigFileFormatVersion"), _T(""));
            SetDlgItemText(hDlg, IDC_ZM_CFG_FORMATVER, ver.c_str());
            const int cfgDpi = ReadIniInt(model->configFilePath.c_str(), _T("General"), _T("ConfigDPI"), 96);
            SetDlgItemText(hDlg, IDC_ZM_CFG_CONFIGDPI, FormatInt(cfgDpi).c_str());

            SetDlgItemInt(hDlg, IDC_ZM_G_MAXSTREAM, (UINT)model->matrix.GetMaxStream(), FALSE);
            SetDlgItemInt(hDlg, IDC_ZM_G_SPEEDVAR, (UINT)model->matrix.GetSpeedVariance(), FALSE);
            SetDlgItemInt(hDlg, IDC_ZM_G_REFRESHTIME, (UINT)model->refreshTime, FALSE);

            CheckDlgButton(hDlg, IDC_ZM_G_MONO_CLEANUP, model->matrix.GetMonotonousCleanupEnabled() ? BST_CHECKED : BST_UNCHECKED);
            SetDlgItemInt(hDlg, IDC_ZM_G_BACKTRACE, (UINT)model->matrix.GetBackTrace(), FALSE);
            CheckDlgButton(hDlg, IDC_ZM_G_RAND_CLEANUP, model->matrix.GetRandomizedCleanupEnabled() ? BST_CHECKED : BST_UNCHECKED);
            SetDlgItemInt(hDlg, IDC_ZM_G_LEADING, (UINT)model->matrix.GetLeading(), FALSE);
            SetDlgItemInt(hDlg, IDC_ZM_G_SPACEPAD, (UINT)model->matrix.GetSpacePad(), FALSE);

            // Priority combo
            struct PriItem { const TCHAR* label; DWORD value; };
            const PriItem priItems[] = {
                { _T("Idle"), IDLE_PRIORITY_CLASS },
                { _T("Below Normal"), BELOW_NORMAL_PRIORITY_CLASS },
                { _T("Normal"), NORMAL_PRIORITY_CLASS },
                { _T("Above Normal"), ABOVE_NORMAL_PRIORITY_CLASS },
                { _T("High"), HIGH_PRIORITY_CLASS },
                { _T("Realtime"), REALTIME_PRIORITY_CLASS },
            };
            HWND hPri = GetDlgItem(hDlg, IDC_ZM_G_PRIORITY);
            int sel = 0;
            if(hPri)
            {
                for(int i = 0; i < (int)(sizeof(priItems) / sizeof(priItems[0])); ++i)
                {
                    int idx = (int)SendMessage(hPri, CB_ADDSTRING, 0, (LPARAM)priItems[i].label);
                    SendMessage(hPri, CB_SETITEMDATA, idx, (LPARAM)priItems[i].value);
                    if(priItems[i].value == model->priorityClass)
                        sel = idx;
                }
                SendMessage(hPri, CB_SETCURSEL, sel, 0);
            }

            // Special string probability slider
            HWND hTrack = GetDlgItem(hDlg, IDC_ZM_G_SPECIAL_PROB_SLIDER);
            if(hTrack)
            {
                SendMessage(hTrack, TBM_SETRANGE, (WPARAM)TRUE, (LPARAM)MAKELONG(0, 100));
                const float p = model->matrix.GetSpecialStringStreamProbability();
                int pos = (int)std::lround(std::clamp(p, 0.0f, 1.0f) * 100.0f);
                SendMessage(hTrack, TBM_SETPOS, (WPARAM)TRUE, (LPARAM)pos);
                General_UpdateProbLabel(hDlg);
            }

            SetHelpText(hDlg, IDC_ZM_G_HELP, _T("Adjust core timing and stream behavior. Hover/focus a control to see details here."));
            return TRUE;
        }

        case WM_HSCROLL:
        {
            if((HWND)lParam == GetDlgItem(hDlg, IDC_ZM_G_SPECIAL_PROB_SLIDER))
            {
                General_UpdateProbLabel(hDlg);
                MarkPageChanged(hDlg);
            }
            return TRUE;
        }

        case WM_COMMAND:
        {
            const int id = LOWORD(wParam);
            const int code = HIWORD(wParam);
            if((code == EN_CHANGE || code == BN_CLICKED || code == CBN_SELCHANGE) && model)
            {
                MarkPageChanged(hDlg);
            }

            if(code == EN_SETFOCUS || code == BN_SETFOCUS || code == CBN_SETFOCUS)
            {
                General_SetHelpForControl(hDlg, id);
            }
            return FALSE;
        }

        case WM_NOTIFY:
        {
            LPNMHDR hdr = (LPNMHDR)lParam;
            if(!hdr) break;
            if(hdr->code == PSN_APPLY)
            {
                if(!model)
                {
                    SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                    return TRUE;
                }

                BOOL ok = FALSE;
                UINT vMax = GetDlgItemInt(hDlg, IDC_ZM_G_MAXSTREAM, &ok, FALSE);
                if(!ok || vMax == 0) { ShowParseError(hDlg, _T("MaxStream")); SetFocus(GetDlgItem(hDlg, IDC_ZM_G_MAXSTREAM)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetMaxStream((unsigned int)vMax);

                UINT vVar = GetDlgItemInt(hDlg, IDC_ZM_G_SPEEDVAR, &ok, FALSE);
                if(!ok) { ShowParseError(hDlg, _T("SpeedVariance")); SetFocus(GetDlgItem(hDlg, IDC_ZM_G_SPEEDVAR)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetSpeedVariance((unsigned int)vVar);

                UINT vRef = GetDlgItemInt(hDlg, IDC_ZM_G_REFRESHTIME, &ok, FALSE);
                if(!ok || vRef == 0) { ShowParseError(hDlg, _T("RefreshTime")); SetFocus(GetDlgItem(hDlg, IDC_ZM_G_REFRESHTIME)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->refreshTime = vRef;

                model->matrix.SetMonotonousCleanupEnabled(IsDlgButtonChecked(hDlg, IDC_ZM_G_MONO_CLEANUP) == BST_CHECKED);
                UINT vBT = GetDlgItemInt(hDlg, IDC_ZM_G_BACKTRACE, &ok, FALSE);
                if(!ok) { ShowParseError(hDlg, _T("BackTrace")); SetFocus(GetDlgItem(hDlg, IDC_ZM_G_BACKTRACE)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetBackTrace((unsigned int)vBT);

                model->matrix.SetRandomizedCleanupEnabled(IsDlgButtonChecked(hDlg, IDC_ZM_G_RAND_CLEANUP) == BST_CHECKED);
                UINT vLead = GetDlgItemInt(hDlg, IDC_ZM_G_LEADING, &ok, FALSE);
                if(!ok) { ShowParseError(hDlg, _T("Leading")); SetFocus(GetDlgItem(hDlg, IDC_ZM_G_LEADING)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetLeading((unsigned int)vLead);

                UINT vPad = GetDlgItemInt(hDlg, IDC_ZM_G_SPACEPAD, &ok, FALSE);
                if(!ok) { ShowParseError(hDlg, _T("SpacePad")); SetFocus(GetDlgItem(hDlg, IDC_ZM_G_SPACEPAD)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetSpacePad((unsigned int)vPad);

                HWND hPri = GetDlgItem(hDlg, IDC_ZM_G_PRIORITY);
                if(hPri)
                {
                    int sel = (int)SendMessage(hPri, CB_GETCURSEL, 0, 0);
                    if(sel >= 0)
                    {
                        DWORD pc = (DWORD)SendMessage(hPri, CB_GETITEMDATA, sel, 0);
                        model->priorityClass = pc;
                        if(pc == REALTIME_PRIORITY_CLASS)
                        {
                            ShowWarning(hDlg, _T("REALTIME priority can make your system unresponsive. Use with caution."));
                        }
                    }
                }

                HWND hTrack = GetDlgItem(hDlg, IDC_ZM_G_SPECIAL_PROB_SLIDER);
                if(hTrack)
                {
                    int pos = (int)SendMessage(hTrack, TBM_GETPOS, 0, 0);
                    pos = std::clamp(pos, 0, 100);
                    model->matrix.SetSpecialStringStreamProbability((float)pos / 100.0f);
                }

                SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;
        }
    }
    return FALSE;
}

static void Text_SetHelpForControl(HWND hDlg, int ctrlId)
{
    switch(ctrlId)
    {
        case IDC_ZM_T_CHOOSE_FONT:
        case IDC_ZM_T_FONT_SUMMARY:
            SetHelpText(hDlg, IDC_ZM_T_HELP, _T("Text font used for the main matrix characters."));
            break;
        case IDC_ZM_T_ADV_FONT:
            SetHelpText(hDlg, IDC_ZM_T_HELP, _T("Advanced LOGFONT fields (rarely needed)."));
            break;
        case IDC_ZM_T_CHARSET:
            SetHelpText(hDlg, IDC_ZM_T_HELP, _T("CharSet: characters used by the streams. Comma or newline separated; numbers are treated as Unicode code points."));
            break;
        default:
            break;
    }
}

static void Text_UpdateFontSummary(HWND hDlg, const LOGFONT& lf, UINT dpi)
{
    SetDlgItemText(hDlg, IDC_ZM_T_FONT_SUMMARY, FormatFontSummary(lf, dpi).c_str());
}

static INT_PTR CALLBACK ZM_TextPageProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* model = reinterpret_cast<ZM_ConfigUiModel*>(GetWindowLongPtr(hDlg, GWLP_USERDATA));
    switch(msg)
    {
        case WM_INITDIALOG:
        {
            auto* psp = reinterpret_cast<PROPSHEETPAGE*>(lParam);
            model = reinterpret_cast<ZM_ConfigUiModel*>(psp ? psp->lParam : 0);
            SetWindowLongPtr(hDlg, GWLP_USERDATA, (LONG_PTR)model);
            if(!model) return TRUE;

            LOGFONT lf = {};
            GetObject(model->matrix.GetFont(), sizeof(LOGFONT), &lf);
            Text_UpdateFontSummary(hDlg, lf, model->currentDpi);

            auto cs = FormatCharSetList(&model->matrix);
            cs = ReplaceAll(cs, _T(", "), _T("\r\n"));
            SetDlgItemText(hDlg, IDC_ZM_T_CHARSET, cs.c_str());

            SetHelpText(hDlg, IDC_ZM_T_HELP, _T("Configure text font and the character set."));
            return TRUE;
        }

        case WM_COMMAND:
        {
            const int id = LOWORD(wParam);
            const int code = HIWORD(wParam);
            if((code == EN_CHANGE || code == BN_CLICKED || code == CBN_SELCHANGE) && model)
            {
                MarkPageChanged(hDlg);
            }


            if(code == BN_CLICKED && model)
            {
                if(id == IDC_ZM_T_CHOOSE_FONT)
                {
                    LOGFONT lf = {};
                    GetObject(model->matrix.GetFont(), sizeof(LOGFONT), &lf);
                    if(ShowPickFontDialog(hDlg, lf))
                    {
                        model->matrix.SetLogFont(lf);
                        Text_UpdateFontSummary(hDlg, lf, model->currentDpi);
                        MarkPageChanged(hDlg);
                    }
                    return TRUE;
                }
                if(id == IDC_ZM_T_ADV_FONT)
                {
                    LOGFONT lf = {};
                    GetObject(model->matrix.GetFont(), sizeof(LOGFONT), &lf);
                    INT_PTR ret = DialogBoxParam(GetModuleHandle(NULL), MAKEINTRESOURCE(IDD_ZM_FONT_ADVANCED), hDlg, ZM_FontAdvancedDlgProc, (LPARAM)&lf);
                    if(ret == IDOK)
                    {
                        model->matrix.SetLogFont(lf);
                        Text_UpdateFontSummary(hDlg, lf, model->currentDpi);
                        MarkPageChanged(hDlg);
                    }
                    return TRUE;
                }
            }

            if(code == EN_CHANGE && id == IDC_ZM_T_CHARSET)
            {
                MarkPageChanged(hDlg);
            }

            if(code == EN_SETFOCUS || code == BN_SETFOCUS)
            {
                Text_SetHelpForControl(hDlg, id);
            }
            return FALSE;
        }

        case WM_NOTIFY:
        {
            LPNMHDR hdr = (LPNMHDR)lParam;
            if(!hdr) break;
            if(hdr->code == PSN_APPLY)
            {
                if(!model)
                {
                    SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                    return TRUE;
                }

                auto cs = GetDlgItemTextString(hDlg, IDC_ZM_T_CHARSET);
                cs = ReplaceAll(cs, _T("\r\n"), _T(","));
                ReplaceCharsInPlace(cs, _T('\r'), _T(','));
                ReplaceCharsInPlace(cs, _T('\n'), _T(','));

                std::vector<TCHAR> chars;
                ParseCharSetList(cs, chars);
                if(chars.empty())
                {
                    ShowWarning(hDlg, _T("CharSet cannot be empty."));
                    SetFocus(GetDlgItem(hDlg, IDC_ZM_T_CHARSET));
                    SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
                    return TRUE;
                }

                model->matrix.SetValidCharSet(chars.data(), (unsigned int)chars.size());

                SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;
        }
    }
    return FALSE;
}

static void Colors_SetHelpForControl(HWND hDlg, int ctrlId)
{
    switch(ctrlId)
    {
        case IDC_ZM_C_FGCOLOR:
        case IDC_ZM_C_FGCOLOR_PICK:
            SetHelpText(hDlg, IDC_ZM_C_HELP, _T("FGColor: Main character color (RGBA)."));
            break;
        case IDC_ZM_C_FADECOLOR:
        case IDC_ZM_C_FADECOLOR_PICK:
            SetHelpText(hDlg, IDC_ZM_C_HELP, _T("FadeColor: Fading tail color (RGBA)."));
            break;
        case IDC_ZM_C_BGCOLOR:
        case IDC_ZM_C_BGCOLOR_PICK:
            SetHelpText(hDlg, IDC_ZM_C_HELP, _T("BGColor: Background color when BGMode is Color (RGBA)."));
            break;
        case IDC_ZM_C_BGMODE:
            SetHelpText(hDlg, IDC_ZM_C_HELP, _T("BGMode: Bitmap uses the captured desktop; Color uses BGColor."));
            break;
        case IDC_ZM_C_BLENDMODE:
            SetHelpText(hDlg, IDC_ZM_C_HELP, _T("BlendMode: How matrix pixels blend with the background (XOR/AND/OR)."));
            break;
        case IDC_ZM_C_SFGCOLOR:
        case IDC_ZM_C_SFGCOLOR_PICK:
            SetHelpText(hDlg, IDC_ZM_C_HELP, _T("SpecialStringFGColor: Special string foreground color (RGBA)."));
            break;
        case IDC_ZM_C_SFADECOLOR:
        case IDC_ZM_C_SFADECOLOR_PICK:
            SetHelpText(hDlg, IDC_ZM_C_HELP, _T("SpecialStringFadeColor: Special string fade color (RGBA)."));
            break;
        case IDC_ZM_C_SBGCOLOR:
        case IDC_ZM_C_SBGCOLOR_PICK:
            SetHelpText(hDlg, IDC_ZM_C_HELP, _T("SpecialStringBGColor: Special string background color (RGBA)."));
            break;
        default:
            break;
    }
}

static bool ParseColorFromEdit(HWND hDlg, int editId, BYTE& r, BYTE& g, BYTE& b, BYTE& a)
{
    const auto s = GetDlgItemTextString(hDlg, editId);
    return ParseColorRGBA(s, r, g, b, a);
}

static void Colors_SetEditFromRGBA(HWND hDlg, int editId, BYTE r, BYTE g, BYTE b, BYTE a)
{
    SetDlgItemText(hDlg, editId, FormatColorRGBA(r, g, b, a).c_str());
}

static void Colors_OnPickColor(HWND hDlg, int editId)
{
    BYTE r=0,g=0,b=0,a=255;
    if(!ParseColorFromEdit(hDlg, editId, r, g, b, a))
    {
        // If parse fails, still allow choosing RGB with a default.
        r = g = b = 0; a = 255;
    }

    COLORREF out = RGB(r, g, b);
    if(ShowPickColorDialog(hDlg, RGB(r, g, b), out))
    {
        BYTE nr = GetRValue(out);
        BYTE ng = GetGValue(out);
        BYTE nb = GetBValue(out);
        Colors_SetEditFromRGBA(hDlg, editId, nr, ng, nb, a);
    }
}

static INT_PTR CALLBACK ZM_ColorsPageProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* model = reinterpret_cast<ZM_ConfigUiModel*>(GetWindowLongPtr(hDlg, GWLP_USERDATA));
    switch(msg)
    {
        case WM_INITDIALOG:
        {
            auto* psp = reinterpret_cast<PROPSHEETPAGE*>(lParam);
            model = reinterpret_cast<ZM_ConfigUiModel*>(psp ? psp->lParam : 0);
            SetWindowLongPtr(hDlg, GWLP_USERDATA, (LONG_PTR)model);
            if(!model) return TRUE;

            BYTE r, g, b, a;
            model->matrix.GetColor(r, g, b, a);
            Colors_SetEditFromRGBA(hDlg, IDC_ZM_C_FGCOLOR, r, g, b, a);
            model->matrix.GetFadeColor(r, g, b, a);
            Colors_SetEditFromRGBA(hDlg, IDC_ZM_C_FADECOLOR, r, g, b, a);
            model->matrix.GetBGColor(r, g, b, a);
            Colors_SetEditFromRGBA(hDlg, IDC_ZM_C_BGCOLOR, r, g, b, a);

            model->matrix.GetSpecialStringColor(r, g, b, a);
            Colors_SetEditFromRGBA(hDlg, IDC_ZM_C_SFGCOLOR, r, g, b, a);
            model->matrix.GetSpecialStringFadeColor(r, g, b, a);
            Colors_SetEditFromRGBA(hDlg, IDC_ZM_C_SFADECOLOR, r, g, b, a);
            model->matrix.GetSpecialStringBGColor(r, g, b, a);
            Colors_SetEditFromRGBA(hDlg, IDC_ZM_C_SBGCOLOR, r, g, b, a);

            // BG mode combo
            HWND hBG = GetDlgItem(hDlg, IDC_ZM_C_BGMODE);
            if(hBG)
            {
                int idx0 = (int)SendMessage(hBG, CB_ADDSTRING, 0, (LPARAM)_T("Bitmap"));
                SendMessage(hBG, CB_SETITEMDATA, idx0, (LPARAM)bgmodeBitmap);
                int idx1 = (int)SendMessage(hBG, CB_ADDSTRING, 0, (LPARAM)_T("Color"));
                SendMessage(hBG, CB_SETITEMDATA, idx1, (LPARAM)bgmodeColor);
                const int cur = (int)model->matrix.GetBGMode();
                SendMessage(hBG, CB_SETCURSEL, cur == bgmodeColor ? idx1 : idx0, 0);
            }

            // Blend mode combo
            HWND hBlend = GetDlgItem(hDlg, IDC_ZM_C_BLENDMODE);
            if(hBlend)
            {
                int idx0 = (int)SendMessage(hBlend, CB_ADDSTRING, 0, (LPARAM)_T("XOR"));
                SendMessage(hBlend, CB_SETITEMDATA, idx0, (LPARAM)blendmodeXOR);
                int idx1 = (int)SendMessage(hBlend, CB_ADDSTRING, 0, (LPARAM)_T("AND"));
                SendMessage(hBlend, CB_SETITEMDATA, idx1, (LPARAM)blendmodeAND);
                int idx2 = (int)SendMessage(hBlend, CB_ADDSTRING, 0, (LPARAM)_T("OR"));
                SendMessage(hBlend, CB_SETITEMDATA, idx2, (LPARAM)blendmodeOR);
                const int cur = (int)model->matrix.GetBlendMode();
                int sel = idx2;
                if(cur == blendmodeXOR) sel = idx0;
                else if(cur == blendmodeAND) sel = idx1;
                SendMessage(hBlend, CB_SETCURSEL, sel, 0);
            }

            SetHelpText(hDlg, IDC_ZM_C_HELP, _T("Edit colors as {R,G,B,A}, CSV, or hex (RRGGBB / AARRGGBB)."));
            return TRUE;
        }

        case WM_COMMAND:
        {
            const int id = LOWORD(wParam);
            const int code = HIWORD(wParam);
            if((code == EN_CHANGE || code == BN_CLICKED || code == CBN_SELCHANGE) && model)
            {
                MarkPageChanged(hDlg);
            }


            if(code == BN_CLICKED)
            {
                switch(id)
                {
                    case IDC_ZM_C_FGCOLOR_PICK: Colors_OnPickColor(hDlg, IDC_ZM_C_FGCOLOR); MarkPageChanged(hDlg); return TRUE;
                    case IDC_ZM_C_FADECOLOR_PICK: Colors_OnPickColor(hDlg, IDC_ZM_C_FADECOLOR); MarkPageChanged(hDlg); return TRUE;
                    case IDC_ZM_C_BGCOLOR_PICK: Colors_OnPickColor(hDlg, IDC_ZM_C_BGCOLOR); MarkPageChanged(hDlg); return TRUE;
                    case IDC_ZM_C_SFGCOLOR_PICK: Colors_OnPickColor(hDlg, IDC_ZM_C_SFGCOLOR); MarkPageChanged(hDlg); return TRUE;
                    case IDC_ZM_C_SFADECOLOR_PICK: Colors_OnPickColor(hDlg, IDC_ZM_C_SFADECOLOR); MarkPageChanged(hDlg); return TRUE;
                    case IDC_ZM_C_SBGCOLOR_PICK: Colors_OnPickColor(hDlg, IDC_ZM_C_SBGCOLOR); MarkPageChanged(hDlg); return TRUE;
                    default: break;
                }
            }

            if(code == EN_CHANGE || code == CBN_SELCHANGE)
            {
                MarkPageChanged(hDlg);
            }

            if(code == EN_SETFOCUS || code == BN_SETFOCUS || code == CBN_SETFOCUS)
            {
                Colors_SetHelpForControl(hDlg, id);
            }
            return FALSE;
        }

        case WM_NOTIFY:
        {
            LPNMHDR hdr = (LPNMHDR)lParam;
            if(!hdr) break;
            if(hdr->code == PSN_APPLY)
            {
                if(!model)
                {
                    SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                    return TRUE;
                }

                BYTE r, g, b, a;
                if(!ParseColorFromEdit(hDlg, IDC_ZM_C_FGCOLOR, r, g, b, a)) { ShowParseError(hDlg, _T("FGColor")); SetFocus(GetDlgItem(hDlg, IDC_ZM_C_FGCOLOR)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetColor(r, g, b, a);
                if(!ParseColorFromEdit(hDlg, IDC_ZM_C_FADECOLOR, r, g, b, a)) { ShowParseError(hDlg, _T("FadeColor")); SetFocus(GetDlgItem(hDlg, IDC_ZM_C_FADECOLOR)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetFadeColor(r, g, b, a);
                if(!ParseColorFromEdit(hDlg, IDC_ZM_C_BGCOLOR, r, g, b, a)) { ShowParseError(hDlg, _T("BGColor")); SetFocus(GetDlgItem(hDlg, IDC_ZM_C_BGCOLOR)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetBGColor(r, g, b, a);

                if(!ParseColorFromEdit(hDlg, IDC_ZM_C_SFGCOLOR, r, g, b, a)) { ShowParseError(hDlg, _T("SpecialStringFGColor")); SetFocus(GetDlgItem(hDlg, IDC_ZM_C_SFGCOLOR)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetSpecialStringColor(r, g, b, a);
                if(!ParseColorFromEdit(hDlg, IDC_ZM_C_SFADECOLOR, r, g, b, a)) { ShowParseError(hDlg, _T("SpecialStringFadeColor")); SetFocus(GetDlgItem(hDlg, IDC_ZM_C_SFADECOLOR)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetSpecialStringFadeColor(r, g, b, a);
                if(!ParseColorFromEdit(hDlg, IDC_ZM_C_SBGCOLOR, r, g, b, a)) { ShowParseError(hDlg, _T("SpecialStringBGColor")); SetFocus(GetDlgItem(hDlg, IDC_ZM_C_SBGCOLOR)); SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE); return TRUE; }
                model->matrix.SetSpecialStringBGColor(r, g, b, a);

                // BGMode
                HWND hBG = GetDlgItem(hDlg, IDC_ZM_C_BGMODE);
                if(hBG)
                {
                    int sel = (int)SendMessage(hBG, CB_GETCURSEL, 0, 0);
                    if(sel >= 0)
                    {
                        int mode = (int)SendMessage(hBG, CB_GETITEMDATA, sel, 0);
                        model->matrix.SetBGMode((TBGMode)mode);
                    }
                }

                // BlendMode
                HWND hBlend = GetDlgItem(hDlg, IDC_ZM_C_BLENDMODE);
                if(hBlend)
                {
                    int sel = (int)SendMessage(hBlend, CB_GETCURSEL, 0, 0);
                    if(sel >= 0)
                    {
                        int mode = (int)SendMessage(hBlend, CB_GETITEMDATA, sel, 0);
                        model->matrix.SetBlendMode((TBlendMode)mode);
                    }
                }

                SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;
        }
    }
    return FALSE;
}

static void Special_SetHelpForControl(HWND hDlg, int ctrlId)
{
    switch(ctrlId)
    {
        case IDC_ZM_S_CHOOSE_FONT:
        case IDC_ZM_S_FONT_SUMMARY:
            SetHelpText(hDlg, IDC_ZM_S_HELP, _T("Font used for special strings."));
            break;
        case IDC_ZM_S_ADV_FONT:
            SetHelpText(hDlg, IDC_ZM_S_HELP, _T("Advanced LOGFONT fields (rarely needed)."));
            break;
        case IDC_ZM_S_STRINGS:
            SetHelpText(hDlg, IDC_ZM_S_HELP, _T("Strings: Special phrases that can appear (one per line)."));
            break;
        default:
            break;
    }
}

static void Special_UpdateFontSummary(HWND hDlg, const LOGFONT& lf, UINT dpi)
{
    SetDlgItemText(hDlg, IDC_ZM_S_FONT_SUMMARY, FormatFontSummary(lf, dpi).c_str());
}

static INT_PTR CALLBACK ZM_SpecialTextPageProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* model = reinterpret_cast<ZM_ConfigUiModel*>(GetWindowLongPtr(hDlg, GWLP_USERDATA));
    switch(msg)
    {
        case WM_INITDIALOG:
        {
            auto* psp = reinterpret_cast<PROPSHEETPAGE*>(lParam);
            model = reinterpret_cast<ZM_ConfigUiModel*>(psp ? psp->lParam : 0);
            SetWindowLongPtr(hDlg, GWLP_USERDATA, (LONG_PTR)model);
            if(!model) return TRUE;

            LOGFONT lf = {};
            GetObject(model->matrix.GetSpecialStringFont(), sizeof(LOGFONT), &lf);
            Special_UpdateFontSummary(hDlg, lf, model->currentDpi);

            auto ss = FormatSpecialStrings(&model->matrix);
            ss = ReplaceAll(ss, _T("|"), _T("\r\n"));
            SetDlgItemText(hDlg, IDC_ZM_S_STRINGS, ss.c_str());

            SetHelpText(hDlg, IDC_ZM_S_HELP, _T("Configure special-string font and text."));
            return TRUE;
        }

        case WM_COMMAND:
        {
            const int id = LOWORD(wParam);
            const int code = HIWORD(wParam);
            if((code == EN_CHANGE || code == BN_CLICKED || code == CBN_SELCHANGE) && model)
            {
                MarkPageChanged(hDlg);
            }


            if(code == BN_CLICKED && model)
            {
                if(id == IDC_ZM_S_CHOOSE_FONT)
                {
                    LOGFONT lf = {};
                    GetObject(model->matrix.GetSpecialStringFont(), sizeof(LOGFONT), &lf);
                    if(ShowPickFontDialog(hDlg, lf))
                    {
                        model->matrix.SetSpecialStringLogFont(lf);
                        Special_UpdateFontSummary(hDlg, lf, model->currentDpi);
                        MarkPageChanged(hDlg);
                    }
                    return TRUE;
                }
                if(id == IDC_ZM_S_ADV_FONT)
                {
                    LOGFONT lf = {};
                    GetObject(model->matrix.GetSpecialStringFont(), sizeof(LOGFONT), &lf);
                    INT_PTR ret = DialogBoxParam(GetModuleHandle(NULL), MAKEINTRESOURCE(IDD_ZM_FONT_ADVANCED), hDlg, ZM_FontAdvancedDlgProc, (LPARAM)&lf);
                    if(ret == IDOK)
                    {
                        model->matrix.SetSpecialStringLogFont(lf);
                        Special_UpdateFontSummary(hDlg, lf, model->currentDpi);
                        MarkPageChanged(hDlg);
                    }
                    return TRUE;
                }
            }

            if(code == EN_CHANGE && id == IDC_ZM_S_STRINGS)
            {
                MarkPageChanged(hDlg);
            }

            if(code == EN_SETFOCUS || code == BN_SETFOCUS)
            {
                Special_SetHelpForControl(hDlg, id);
            }
            return FALSE;
        }

        case WM_NOTIFY:
        {
            LPNMHDR hdr = (LPNMHDR)lParam;
            if(!hdr) break;
            if(hdr->code == PSN_APPLY)
            {
                if(!model)
                {
                    SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                    return TRUE;
                }

                auto ss = GetDlgItemTextString(hDlg, IDC_ZM_S_STRINGS);
                ss = ReplaceAll(ss, _T("\r\n"), _T("|"));
                ReplaceCharsInPlace(ss, _T('\r'), _T('|'));
                ReplaceCharsInPlace(ss, _T('\n'), _T('|'));

                std::vector<std::basic_string<TCHAR>> parsed;
                ParseSpecialStrings(ss, parsed);

                model->matrix.ClearValidSpecialStringSet();
                for(const auto& s : parsed)
                {
                    model->matrix.AddSpecialStringToValidSet(s.c_str());
                }

                SetWindowLongPtr(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;
        }
    }
    return FALSE;
}

static void LoadLogFontFromSection(const TCHAR* file, const TCHAR* section, LOGFONT& lf)
{
    lf.lfHeight = ReadIniInt(file, section, _T("FontHeight"), lf.lfHeight);
    lf.lfWidth = ReadIniInt(file, section, _T("FontWidth"), lf.lfWidth);
    lf.lfEscapement = ReadIniInt(file, section, _T("FontEscapement"), lf.lfEscapement);
    lf.lfOrientation = ReadIniInt(file, section, _T("FontOrientation"), lf.lfOrientation);
    lf.lfWeight = ReadIniInt(file, section, _T("FontWeight"), lf.lfWeight);

    lf.lfItalic = (BYTE)ReadIniInt(file, section, _T("FontItalic"), lf.lfItalic);
    lf.lfUnderline = (BYTE)ReadIniInt(file, section, _T("FontUnderline"), lf.lfUnderline);
    lf.lfStrikeOut = (BYTE)ReadIniInt(file, section, _T("FontStrikeOut"), lf.lfStrikeOut);
    lf.lfCharSet = (BYTE)ReadIniInt(file, section, _T("FontCharSet"), lf.lfCharSet);
    lf.lfOutPrecision = (BYTE)ReadIniInt(file, section, _T("FontOutPrecision"), lf.lfOutPrecision);
    lf.lfClipPrecision = (BYTE)ReadIniInt(file, section, _T("FontClipPrecision"), lf.lfClipPrecision);
    lf.lfQuality = (BYTE)ReadIniInt(file, section, _T("FontQuality"), lf.lfQuality);

    int pitch = ReadIniInt(file, section, _T("FontPitch"), lf.lfPitchAndFamily & 0x03);
    int fam = ReadIniInt(file, section, _T("FontFamily"), lf.lfPitchAndFamily & 0xF0);
    lf.lfPitchAndFamily = (BYTE)((pitch & 0x03) | (fam & 0xF0));

    auto name = ReadIniString(file, section, _T("FontName"), lf.lfFaceName);
    _tcsncpy_s(lf.lfFaceName, name.c_str(), LF_FACESIZE - 1);
}

static void SaveLogFontToSection(const TCHAR* file, const TCHAR* section, const LOGFONT& lf)
{
    WritePrivateProfileString(section, _T("FontHeight"), FormatInt(lf.lfHeight).c_str(), file);
    WritePrivateProfileString(section, _T("FontWidth"), FormatInt(lf.lfWidth).c_str(), file);
    WritePrivateProfileString(section, _T("FontEscapement"), FormatInt(lf.lfEscapement).c_str(), file);
    WritePrivateProfileString(section, _T("FontOrientation"), FormatInt(lf.lfOrientation).c_str(), file);
    WritePrivateProfileString(section, _T("FontWeight"), FormatInt(lf.lfWeight).c_str(), file);

    WritePrivateProfileString(section, _T("FontItalic"), FormatInt((int)lf.lfItalic).c_str(), file);
    WritePrivateProfileString(section, _T("FontUnderline"), FormatInt((int)lf.lfUnderline).c_str(), file);
    WritePrivateProfileString(section, _T("FontStrikeOut"), FormatInt((int)lf.lfStrikeOut).c_str(), file);
    WritePrivateProfileString(section, _T("FontCharSet"), FormatInt((int)lf.lfCharSet).c_str(), file);
    WritePrivateProfileString(section, _T("FontOutPrecision"), FormatInt((int)lf.lfOutPrecision).c_str(), file);
    WritePrivateProfileString(section, _T("FontClipPrecision"), FormatInt((int)lf.lfClipPrecision).c_str(), file);
    WritePrivateProfileString(section, _T("FontQuality"), FormatInt((int)lf.lfQuality).c_str(), file);

    WritePrivateProfileString(section, _T("FontPitch"), FormatInt(lf.lfPitchAndFamily & 0x03).c_str(), file);
    WritePrivateProfileString(section, _T("FontFamily"), FormatInt(lf.lfPitchAndFamily & 0xF0).c_str(), file);

    WritePrivateProfileString(section, _T("FontName"), lf.lfFaceName, file);
}

static void ParseCharSetList(const std::basic_string<TCHAR>& s, std::vector<TCHAR>& outChars)
{
    outChars.clear();

    std::basic_stringstream<TCHAR> ss(s);
    std::basic_string<TCHAR> tok;
    while(std::getline(ss, tok, _T(',')))
    {
        tok = Trim(tok);
        if(tok.empty()) continue;

        if(tok.size() >= 2 && ((tok.front() == _T('"') && tok.back() == _T('"')) || (tok.front() == _T('\'') && tok.back() == _T('\''))))
        {
            tok = tok.substr(1, tok.size() - 2);
        }

        if(tok.empty()) continue;

        if(tok.size() == 1)
        {
            outChars.push_back(tok[0]);
            continue;
        }

        int v = 0;
        if(TryParseInt(tok, v))
        {
            if(v >= 0 && v <= 0xFFFF)
            {
                outChars.push_back(static_cast<TCHAR>(v));
                continue;
            }
        }

        outChars.push_back(tok[0]);
    }

    std::vector<TCHAR> dedup;
    for(TCHAR c : outChars)
    {
        if(std::find(dedup.begin(), dedup.end(), c) == dedup.end())
            dedup.push_back(c);
    }
    outChars.swap(dedup);
}

static std::basic_string<TCHAR> FormatCharSetList(const IzsMatrix* m)
{
    const unsigned int n = m->GetNumCharsInSet();
    const _TCHAR* set = m->GetValidCharSet();

    std::basic_string<TCHAR> out;
    for(unsigned int i = 0; i < n; ++i)
    {
        if(i != 0) out += _T(", ");
        out.push_back(set[i]);
    }
    return out;
}

static void ParseSpecialStrings(const std::basic_string<TCHAR>& s, std::vector<std::basic_string<TCHAR>>& out)
{
    out.clear();
    auto t = Trim(s);
    if(t.empty()) return;

    std::basic_string<TCHAR> normalized = t;

    for(size_t pos = 0; (pos = normalized.find(_T("\\n"), pos)) != std::basic_string<TCHAR>::npos; )
    {
        normalized.replace(pos, 2, _T("|"));
        pos += 1;
    }

    std::basic_stringstream<TCHAR> ss(normalized);
    std::basic_string<TCHAR> tok;
    while(std::getline(ss, tok, _T('|')))
    {
        std::basic_stringstream<TCHAR> ss2(tok);
        std::basic_string<TCHAR> tok2;
        while(std::getline(ss2, tok2, _T(';')))
        {
            tok2 = Trim(tok2);
            if(!tok2.empty()) out.push_back(tok2);
        }
    }

    std::vector<std::basic_string<TCHAR>> dedup;
    for(const auto& str : out)
    {
        if(std::find(dedup.begin(), dedup.end(), str) == dedup.end())
            dedup.push_back(str);
    }
    out.swap(dedup);
}

static std::basic_string<TCHAR> FormatSpecialStrings(const IzsMatrix* m)
{
    const unsigned int n = m->GetNumSpecialStringsInSet();
    std::basic_string<TCHAR> out;
    for(unsigned int i = 0; i < n; ++i)
    {
        if(i != 0) out += _T("|");
        out += m->GetValidSpecialString(i);
    }
    return out;
}

static void ScaleLogFontInPlace(LOGFONT& lf, UINT fromDpi, UINT toDpi)
{
    if(fromDpi == 0) fromDpi = 96;
    if(toDpi == 0) toDpi = 96;
    if(fromDpi == toDpi) return;

    if(lf.lfHeight != 0)
        lf.lfHeight = ZM_ScaleIntForDpi(lf.lfHeight, fromDpi, toDpi);
    if(lf.lfWidth != 0)
        lf.lfWidth = ZM_ScaleIntForDpi(lf.lfWidth, fromDpi, toDpi);
}

static bool ApplyConfig(IzsMatrix* m, unsigned int& refreshTime, DWORD& priorityClass, const TCHAR* file, UINT targetDpi)
{
    if(m == nullptr || file == nullptr) return false;

    // ConfigDPI: optional compatibility shim.
    // - Older configs effectively assume 96 DPI.
    // - We normalize on save to 96 DPI and scale on load.
    UINT configDpi = 96;
    {
        int tmp = ReadIniInt(file, _T("General"), _T("ConfigDPI"), 96);
        if(tmp >= 48 && tmp <= 768)
            configDpi = (UINT)tmp;
    }

    // General
    m->SetMaxStream((unsigned int)ReadIniInt(file, _T("General"), _T("MaxStream"), (int)m->GetMaxStream()));
    m->SetSpeedVariance((unsigned int)ReadIniInt(file, _T("General"), _T("SpeedVariance"), (int)m->GetSpeedVariance()));

    m->SetMonotonousCleanupEnabled(ReadIniInt(file, _T("General"), _T("MonotonousCleanupEnabled"), m->GetMonotonousCleanupEnabled() ? 1 : 0) != 0);

    {
        int v = ReadIniInt(file, _T("General"), _T("BackTrace"), (int)m->GetBackTrace());
        v = ZM_ScaleIntForDpi(v, configDpi, targetDpi);
        if(v < 0) v = 0;
        m->SetBackTrace((unsigned int)v);
    }

    m->SetRandomizedCleanupEnabled(ReadIniInt(file, _T("General"), _T("RandomizedCleanupEnabled"), m->GetRandomizedCleanupEnabled() ? 1 : 0) != 0);

    {
        int v = ReadIniInt(file, _T("General"), _T("Leading"), (int)m->GetLeading());
        v = ZM_ScaleIntForDpi(v, configDpi, targetDpi);
        if(v < 0) v = 0;
        m->SetLeading((unsigned int)v);
    }

    {
        int v = ReadIniInt(file, _T("General"), _T("SpacePad"), (int)m->GetSpacePad());
        v = ZM_ScaleIntForDpi(v, configDpi, targetDpi);
        if(v < 0) v = 0;
        m->SetSpacePad((unsigned int)v);
    }

    refreshTime = (unsigned int)ReadIniInt(file, _T("General"), _T("RefreshTime"), (int)refreshTime);

    const auto prStr = ReadIniString(file, _T("General"), _T("PriorityClass"), FormatPriorityClass(priorityClass).c_str());
    priorityClass = ParsePriorityClass(prStr, priorityClass);

    {
        const auto pStr = ReadIniString(file, _T("General"), _T("SpecialStringStreamProbability"), _T("0"));
        float p = m->GetSpecialStringStreamProbability();
        if(TryParseFloat(pStr, p))
        {
            if(p < 0.0f) p = 0.0f;
            if(p > 1.0f) p = 1.0f;
            m->SetSpecialStringStreamProbability(p);
        }
    }

    // Text font + charset
    {
        LOGFONT lf = {};
        GetObject(m->GetFont(), sizeof(LOGFONT), &lf);
        LoadLogFontFromSection(file, _T("Text"), lf);
        ScaleLogFontInPlace(lf, configDpi, targetDpi);
        m->SetLogFont(lf);

        const auto csStr = ReadIniString(file, _T("Text"), _T("CharSet"), _T(""));
        if(!Trim(csStr).empty())
        {
            std::vector<TCHAR> chars;
            ParseCharSetList(csStr, chars);
            if(!chars.empty())
            {
                m->SetValidCharSet(chars.data(), (unsigned int)chars.size());
            }
        }
    }

    // Colors
    {
        BYTE r, g, b, a;

        auto fgStr = ReadIniString(file, _T("Colors"), _T("FGColor"), _T(""));
        if(ParseColorRGBA(fgStr, r, g, b, a)) m->SetColor(r, g, b, a);

        auto fadeStr = ReadIniString(file, _T("Colors"), _T("FadeColor"), _T(""));
        if(ParseColorRGBA(fadeStr, r, g, b, a)) m->SetFadeColor(r, g, b, a);

        auto bgStr = ReadIniString(file, _T("Colors"), _T("BGColor"), _T(""));
        if(ParseColorRGBA(bgStr, r, g, b, a)) m->SetBGColor(r, g, b, a);

        TBGMode bgMode = m->GetBGMode();
        auto bgModeStr = ReadIniString(file, _T("Colors"), _T("BGMode"), FormatBGMode(bgMode).c_str());
        if(ParseBGMode(bgModeStr, bgMode)) m->SetBGMode(bgMode);

        TBlendMode blendMode = m->GetBlendMode();
        auto blendStr = ReadIniString(file, _T("Colors"), _T("BlendMode"), FormatBlendMode(blendMode).c_str());
        if(ParseBlendMode(blendStr, blendMode)) m->SetBlendMode(blendMode);

        auto sfgStr = ReadIniString(file, _T("Colors"), _T("SpecialStringFGColor"), _T(""));
        if(ParseColorRGBA(sfgStr, r, g, b, a)) m->SetSpecialStringColor(r, g, b, a);

        auto sfadeStr = ReadIniString(file, _T("Colors"), _T("SpecialStringFadeColor"), _T(""));
        if(ParseColorRGBA(sfadeStr, r, g, b, a)) m->SetSpecialStringFadeColor(r, g, b, a);

        auto sbgStr = ReadIniString(file, _T("Colors"), _T("SpecialStringBGColor"), _T(""));
        if(ParseColorRGBA(sbgStr, r, g, b, a)) m->SetSpecialStringBGColor(r, g, b, a);
    }

    // Special text
    {
        LOGFONT lf = {};
        GetObject(m->GetSpecialStringFont(), sizeof(LOGFONT), &lf);
        LoadLogFontFromSection(file, _T("SpecialText"), lf);
        ScaleLogFontInPlace(lf, configDpi, targetDpi);
        m->SetSpecialStringLogFont(lf);

        const auto strings = ReadIniString(file, _T("SpecialText"), _T("Strings"), _T(""));
        if(!Trim(strings).empty())
        {
            std::vector<std::basic_string<TCHAR>> parsed;
            ParseSpecialStrings(strings, parsed);

            m->ClearValidSpecialStringSet();
            for(const auto& s2 : parsed)
            {
                m->AddSpecialStringToValidSet(s2.c_str());
            }
        }
    }

    return true;
}

static bool PersistConfig(const IzsMatrix* m, unsigned int refreshTime, DWORD priorityClass, const TCHAR* file, UINT currentDpi)
{
    if(m == nullptr || file == nullptr) return false;

    const UINT kConfigDpi = 96; // Normalize on disk.

    WritePrivateProfileString(_T("General"), _T("ConfigFileFormatVersion"), _T("1.1"), file);
    WritePrivateProfileString(_T("General"), _T("ConfigDPI"), FormatInt((int)kConfigDpi).c_str(), file);

    WritePrivateProfileString(_T("General"), _T("MaxStream"), FormatInt((int)m->GetMaxStream()).c_str(), file);
    WritePrivateProfileString(_T("General"), _T("SpeedVariance"), FormatInt((int)m->GetSpeedVariance()).c_str(), file);

    WritePrivateProfileString(_T("General"), _T("MonotonousCleanupEnabled"), FormatInt(m->GetMonotonousCleanupEnabled() ? 1 : 0).c_str(), file);

    {
        int v = (int)m->GetBackTrace();
        v = ZM_ScaleIntForDpi(v, currentDpi, kConfigDpi);
        if(v < 0) v = 0;
        WritePrivateProfileString(_T("General"), _T("BackTrace"), FormatInt(v).c_str(), file);
    }

    WritePrivateProfileString(_T("General"), _T("RandomizedCleanupEnabled"), FormatInt(m->GetRandomizedCleanupEnabled() ? 1 : 0).c_str(), file);

    {
        int v = (int)m->GetLeading();
        v = ZM_ScaleIntForDpi(v, currentDpi, kConfigDpi);
        if(v < 0) v = 0;
        WritePrivateProfileString(_T("General"), _T("Leading"), FormatInt(v).c_str(), file);
    }

    {
        int v = (int)m->GetSpacePad();
        v = ZM_ScaleIntForDpi(v, currentDpi, kConfigDpi);
        if(v < 0) v = 0;
        WritePrivateProfileString(_T("General"), _T("SpacePad"), FormatInt(v).c_str(), file);
    }

    WritePrivateProfileString(_T("General"), _T("RefreshTime"), FormatInt((int)refreshTime).c_str(), file);
    WritePrivateProfileString(_T("General"), _T("PriorityClass"), FormatPriorityClass(priorityClass).c_str(), file);

    {
        TCHAR buf[64] = {0};
        _stprintf_s(buf, _T("%.9g"), (double)m->GetSpecialStringStreamProbability());
        WritePrivateProfileString(_T("General"), _T("SpecialStringStreamProbability"), buf, file);
    }

    // Text
    {
        LOGFONT lf = {};
        GetObject(m->GetFont(), sizeof(LOGFONT), &lf);
        ScaleLogFontInPlace(lf, currentDpi, kConfigDpi);
        SaveLogFontToSection(file, _T("Text"), lf);
        WritePrivateProfileString(_T("Text"), _T("CharSet"), FormatCharSetList(m).c_str(), file);
    }

    // Colors
    {
        BYTE r, g, b, a;

        m->GetColor(r, g, b, a);
        WritePrivateProfileString(_T("Colors"), _T("FGColor"), FormatColorRGBA(r, g, b, a).c_str(), file);

        m->GetFadeColor(r, g, b, a);
        WritePrivateProfileString(_T("Colors"), _T("FadeColor"), FormatColorRGBA(r, g, b, a).c_str(), file);

        m->GetBGColor(r, g, b, a);
        WritePrivateProfileString(_T("Colors"), _T("BGColor"), FormatColorRGBA(r, g, b, a).c_str(), file);

        WritePrivateProfileString(_T("Colors"), _T("BGMode"), FormatBGMode(m->GetBGMode()).c_str(), file);
        WritePrivateProfileString(_T("Colors"), _T("BlendMode"), FormatBlendMode(m->GetBlendMode()).c_str(), file);

        m->GetSpecialStringColor(r, g, b, a);
        WritePrivateProfileString(_T("Colors"), _T("SpecialStringFGColor"), FormatColorRGBA(r, g, b, a).c_str(), file);

        m->GetSpecialStringFadeColor(r, g, b, a);
        WritePrivateProfileString(_T("Colors"), _T("SpecialStringFadeColor"), FormatColorRGBA(r, g, b, a).c_str(), file);

        m->GetSpecialStringBGColor(r, g, b, a);
        WritePrivateProfileString(_T("Colors"), _T("SpecialStringBGColor"), FormatColorRGBA(r, g, b, a).c_str(), file);
    }

    // SpecialText
    {
        LOGFONT lf = {};
        GetObject(m->GetSpecialStringFont(), sizeof(LOGFONT), &lf);
        ScaleLogFontInPlace(lf, currentDpi, kConfigDpi);
        SaveLogFontToSection(file, _T("SpecialText"), lf);
        WritePrivateProfileString(_T("SpecialText"), _T("Strings"), FormatSpecialStrings(m).c_str(), file);
    }

    return true;
}

bool ZM_LoadConfigFromFile(IzsMatrix* Matrix, unsigned int& RefreshTime, DWORD& Priority, const _TCHAR* FileName, UINT targetDpi)
{
    if(Matrix == nullptr || FileName == nullptr)
        return false;

    if(targetDpi == 0)
        targetDpi = 96;

    return ApplyConfig(Matrix, RefreshTime, Priority, FileName, targetDpi);
}

bool ZM_SaveConfigToFile(const IzsMatrix* Matrix, unsigned int RefreshTime, DWORD Priority, const _TCHAR* FileName, UINT currentDpi)
{
    if(Matrix == nullptr || FileName == nullptr)
        return false;

    if(currentDpi == 0)
        currentDpi = 96;

    return PersistConfig(Matrix, RefreshTime, Priority, FileName, currentDpi);
}



// ---------------------------------------------------------------------------
// Property sheet enhancements
//  - Ensure the footer buttons exist (Defaults, Apply, OK, Cancel) even when
//    a host/property-sheet style hides or omits the standard ones.
//  - When Apply succeeds, persist the config file and request the running
//    app to reload it immediately.
// ---------------------------------------------------------------------------

static const TCHAR* kZmCfgPropOldProc = _T("ZM_CFG_OLDPROC");
static const TCHAR* kZmCfgPropModel   = _T("ZM_CFG_MODEL");
static const TCHAR* kZmCfgPropLayout  = _T("ZM_CFG_LAYOUT");

static const UINT  UWM_ZM_CFG_POSTINIT = WM_APP + 0x5A;

struct ZM_SheetLayout
{
    SIZE minTrack = {};
    RECT rcClient0 = {};
    RECT rcTab0 = {};
    RECT rcOk0 = {};
    RECT rcCancel0 = {};
    RECT rcApply0 = {};
    RECT rcDefaults0 = {};

    int tabRightMargin = 0;
    int tabBottomMargin = 0;

    int okRightMargin = 0;
    int okBottomMargin = 0;

    int cancelRightMargin = 0;
    int cancelBottomMargin = 0;

    int applyRightMargin = 0;
    int applyBottomMargin = 0;

    int defaultsLeftMargin = 0;
    int defaultsBottomMargin = 0;

    bool haveOk = false;
    bool haveCancel = false;
    bool haveApply = false;
    bool haveDefaults = false;

    // True only while the user is actively dragging the dialog border.
    // (WM_ENTERSIZEMOVE/WM_EXITSIZEMOVE scope)
    bool inUserSizeMove = false;

    // One-shot: we grow the dialog by +25% after the property sheet finishes
    // its internal initialization/layout pass.
    bool didInitialGrow = false;
};

static int MeasureButtonWidth(HWND hwndForDc, HFONT hFont, const TCHAR* label, int minW, int paddingPx)
{
    int w = minW;
    if(!hwndForDc || !label) return w;

    HDC hdc = GetDC(hwndForDc);
    if(!hdc) return w;

    HGDIOBJ oldFont = NULL;
    if(hFont) oldFont = SelectObject(hdc, hFont);

    SIZE sz = {};
    if(GetTextExtentPoint32(hdc, label, (int)_tcslen(label), &sz))
    {
        const int ideal = sz.cx + paddingPx;
        if(ideal > w) w = ideal;
    }

    if(oldFont) SelectObject(hdc, oldFont);
    ReleaseDC(hwndForDc, hdc);
    return w;
}

static void GetChildRectClient(HWND parent, HWND child, RECT& out)
{
    out = {};
    if(!parent || !child) return;
    GetWindowRect(child, &out);
    MapWindowPoints(NULL, parent, (LPPOINT)&out, 2);
}

static ZM_SheetLayout* GetSheetLayout(HWND hwnd)
{
    return reinterpret_cast<ZM_SheetLayout*>(GetProp(hwnd, kZmCfgPropLayout));
}


static bool ZM_FileExists(const TCHAR* path)
{
    if(path == nullptr || *path == 0)
        return false;
    DWORD attrs = GetFileAttributes(path);
    return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static std::basic_string<TCHAR> ZM_GetDefaultCfgPath()
{
    // Prefer default.cfg next to the executable, but fall back to the CWD.
    TCHAR buf[MAX_PATH] = {};
    DWORD n = GetModuleFileName(NULL, buf, MAX_PATH);
    if(n > 0 && n < MAX_PATH)
    {
        TCHAR* last = _tcsrchr(buf, _T('\\'));
        if(last)
        {
            *(last + 1) = 0;
            std::basic_string<TCHAR> candidate = buf;
            candidate += _T("default.cfg");
            if(ZM_FileExists(candidate.c_str()))
                return candidate;
        }
    }

    if(ZM_FileExists(_T("default.cfg")))
        return _T("default.cfg");

    return _T("");
}

struct ZM_DefaultConfig
{
    zsMatrix matrix;
    unsigned int refreshTime = 50;
    DWORD priorityClass = IDLE_PRIORITY_CLASS;
    bool loadedFromFile = false;
};

static ZM_DefaultConfig ZM_LoadDefaultConfig(UINT targetDpi)
{
    ZM_DefaultConfig def;
    if(targetDpi == 0) targetDpi = 96;

    const auto path = ZM_GetDefaultCfgPath();
    if(!path.empty())
    {
        def.loadedFromFile = ApplyConfig(&def.matrix, def.refreshTime, def.priorityClass, path.c_str(), targetDpi);
    }

    return def;
}

static void ZM_SelectComboByItemData(HWND combo, LPARAM data)
{
    if(!combo) return;
    const int count = (int)SendMessage(combo, CB_GETCOUNT, 0, 0);
    for(int i = 0; i < count; ++i)
    {
        const LPARAM d = (LPARAM)SendMessage(combo, CB_GETITEMDATA, i, 0);
        if(d == data)
        {
            SendMessage(combo, CB_SETCURSEL, i, 0);
            return;
        }
    }
}

static void ZM_Defaults_General(HWND page, const ZM_DefaultConfig& def)
{
    if(!page) return;

    SetDlgItemInt(page, IDC_ZM_G_MAXSTREAM, (UINT)def.matrix.GetMaxStream(), FALSE);
    SetDlgItemInt(page, IDC_ZM_G_SPEEDVAR, (UINT)def.matrix.GetSpeedVariance(), FALSE);
    SetDlgItemInt(page, IDC_ZM_G_REFRESHTIME, (UINT)def.refreshTime, FALSE);

    CheckDlgButton(page, IDC_ZM_G_MONO_CLEANUP, def.matrix.GetMonotonousCleanupEnabled() ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemInt(page, IDC_ZM_G_BACKTRACE, (UINT)def.matrix.GetBackTrace(), FALSE);
    CheckDlgButton(page, IDC_ZM_G_RAND_CLEANUP, def.matrix.GetRandomizedCleanupEnabled() ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemInt(page, IDC_ZM_G_LEADING, (UINT)def.matrix.GetLeading(), FALSE);
    SetDlgItemInt(page, IDC_ZM_G_SPACEPAD, (UINT)def.matrix.GetSpacePad(), FALSE);

    HWND hPri = GetDlgItem(page, IDC_ZM_G_PRIORITY);
    if(hPri)
    {
        ZM_SelectComboByItemData(hPri, (LPARAM)def.priorityClass);
    }

    HWND hTrack = GetDlgItem(page, IDC_ZM_G_SPECIAL_PROB_SLIDER);
    if(hTrack)
    {
        float p = def.matrix.GetSpecialStringStreamProbability();
        if(p < 0.0f) p = 0.0f;
        if(p > 1.0f) p = 1.0f;
        int pos = (int)std::lround(p * 100.0f);
        SendMessage(hTrack, TBM_SETPOS, (WPARAM)TRUE, (LPARAM)pos);
        General_UpdateProbLabel(page);
    }

    MarkPageChanged(page);
}

static void ZM_Defaults_Text(HWND page, ZM_ConfigUiModel* model, const ZM_DefaultConfig& def)
{
    if(!page || !model) return;

    // Font changes are applied immediately in the UI, so update the model too.
    LOGFONT lf = {};
    GetObject(def.matrix.GetFont(), sizeof(LOGFONT), &lf);
    model->matrix.SetLogFont(lf);
    Text_UpdateFontSummary(page, lf, model->currentDpi);

    auto cs = FormatCharSetList(&def.matrix);
    cs = ReplaceAll(cs, _T(", "), _T("\r\n"));
    SetDlgItemText(page, IDC_ZM_T_CHARSET, cs.c_str());

    MarkPageChanged(page);
}

static void ZM_Defaults_Colors(HWND page, const ZM_DefaultConfig& def)
{
    if(!page) return;

    BYTE r, g, b, a;
    def.matrix.GetColor(r, g, b, a);
    Colors_SetEditFromRGBA(page, IDC_ZM_C_FGCOLOR, r, g, b, a);
    def.matrix.GetFadeColor(r, g, b, a);
    Colors_SetEditFromRGBA(page, IDC_ZM_C_FADECOLOR, r, g, b, a);
    def.matrix.GetBGColor(r, g, b, a);
    Colors_SetEditFromRGBA(page, IDC_ZM_C_BGCOLOR, r, g, b, a);

    def.matrix.GetSpecialStringColor(r, g, b, a);
    Colors_SetEditFromRGBA(page, IDC_ZM_C_SFGCOLOR, r, g, b, a);
    def.matrix.GetSpecialStringFadeColor(r, g, b, a);
    Colors_SetEditFromRGBA(page, IDC_ZM_C_SFADECOLOR, r, g, b, a);
    def.matrix.GetSpecialStringBGColor(r, g, b, a);
    Colors_SetEditFromRGBA(page, IDC_ZM_C_SBGCOLOR, r, g, b, a);

    HWND hBG = GetDlgItem(page, IDC_ZM_C_BGMODE);
    if(hBG)
    {
        ZM_SelectComboByItemData(hBG, (LPARAM)def.matrix.GetBGMode());
    }

    HWND hBlend = GetDlgItem(page, IDC_ZM_C_BLENDMODE);
    if(hBlend)
    {
        ZM_SelectComboByItemData(hBlend, (LPARAM)def.matrix.GetBlendMode());
    }

    MarkPageChanged(page);
}

static void ZM_Defaults_SpecialText(HWND page, ZM_ConfigUiModel* model, const ZM_DefaultConfig& def)
{
    if(!page || !model) return;

    LOGFONT lf = {};
    GetObject(def.matrix.GetSpecialStringFont(), sizeof(LOGFONT), &lf);
    model->matrix.SetSpecialStringLogFont(lf);
    Special_UpdateFontSummary(page, lf, model->currentDpi);

    auto ss = FormatSpecialStrings(&def.matrix);
    ss = ReplaceAll(ss, _T("|"), _T("\r\n"));
    SetDlgItemText(page, IDC_ZM_S_STRINGS, ss.c_str());

    MarkPageChanged(page);
}

static void ApplyDefaultsToAllTabs(HWND sheet, ZM_ConfigUiModel* model)
{
    if(!sheet || !model) return;

    // Reset *all* configuration options to defaults (not just the active tab).
    // Property sheets create all pages up-front in typical configurations, so
    // PropSheet_IndexToHwnd should succeed for each page.
    const ZM_DefaultConfig def = ZM_LoadDefaultConfig(model->currentDpi);

    if(HWND page0 = PropSheet_IndexToHwnd(sheet, 0))
        ZM_Defaults_General(page0, def);
    if(HWND page1 = PropSheet_IndexToHwnd(sheet, 1))
        ZM_Defaults_Text(page1, model, def);
    if(HWND page2 = PropSheet_IndexToHwnd(sheet, 2))
        ZM_Defaults_Colors(page2, def);
    if(HWND page3 = PropSheet_IndexToHwnd(sheet, 3))
        ZM_Defaults_SpecialText(page3, model, def);
}

static void ResizeActivePageToTab(HWND sheet)
{
    HWND hTab  = PropSheet_GetTabControl(sheet);
    HWND hPage = PropSheet_GetCurrentPageHwnd(sheet);
    if(!hTab || !hPage) return;

    RECT rc = {};
    GetClientRect(hTab, &rc);
    TabCtrl_AdjustRect(hTab, FALSE, &rc);
    MapWindowPoints(hTab, sheet, (LPPOINT)&rc, 2);

    SetWindowPos(hPage, NULL,
                 rc.left, rc.top,
                 rc.right - rc.left,
                 rc.bottom - rc.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

static void LayoutPropertySheet(HWND sheet)
{
    auto* layout = GetSheetLayout(sheet);
    if(!layout) return;

    RECT rcClient = {};
    GetClientRect(sheet, &rcClient);

    const int cx = rcClient.right - rcClient.left;
    const int cy = rcClient.bottom - rcClient.top;

    auto moveButton = [&](int id, const RECT& rc0, int rightMargin, int bottomMargin)
    {
        HWND hBtn = GetDlgItem(sheet, id);
        if(!hBtn) return;
        const int w = rc0.right - rc0.left;
        const int h = rc0.bottom - rc0.top;
        const int x = cx - rightMargin - w;
        const int y = cy - bottomMargin - h;
        // Keep footer buttons on top so the active page can't accidentally cover them.
        SetWindowPos(hBtn, HWND_TOP, x, y, w, h, SWP_NOACTIVATE);
    };

    auto moveButtonLeft = [&](int id, const RECT& rc0, int leftMargin, int bottomMargin)
    {
        HWND hBtn = GetDlgItem(sheet, id);
        if(!hBtn) return;
        const int w = rc0.right - rc0.left;
        const int h = rc0.bottom - rc0.top;
        const int x = leftMargin;
        const int y = cy - bottomMargin - h;
        // Keep footer buttons on top so the active page can't accidentally cover them.
        SetWindowPos(hBtn, HWND_TOP, x, y, w, h, SWP_NOACTIVATE);
    };

    // 1) Place footer buttons first.
    //    This ensures we can compute a reliable "footer top" and prevents pages from
    //    covering the button strip when layout metrics were captured early.
    if(layout->haveOk)
        moveButton(IDOK, layout->rcOk0, layout->okRightMargin, layout->okBottomMargin);
    if(layout->haveCancel)
        moveButton(IDCANCEL, layout->rcCancel0, layout->cancelRightMargin, layout->cancelBottomMargin);
    if(layout->haveApply)
        moveButton(ID_APPLY_NOW, layout->rcApply0, layout->applyRightMargin, layout->applyBottomMargin);
    if(layout->haveDefaults)
        moveButtonLeft(IDC_ZM_DEFAULTS, layout->rcDefaults0, layout->defaultsLeftMargin, layout->defaultsBottomMargin);

    // 2) Resize the tab control, but never let it overlap the footer.
    //    If something went sideways (DPI, theme, or control creation timing), the
    //    tab/page area can expand and hide Apply/OK/Cancel.
    int footerTop = cy;
    auto considerFooter = [&](int id)
    {
        HWND h = GetDlgItem(sheet, id);
        if(!h) return;
        if(!IsWindowVisible(h)) return;
        RECT r = {};
        GetChildRectClient(sheet, h, r);
        if(r.top > 0 && r.top < footerTop)
            footerTop = r.top;
    };

    // Only consider *visible* footer controls. Some host/property-sheet
    // configurations create the standard buttons but hide them (e.g. NOBUTTONS).
    // Hidden controls must not steal layout space or prevent us from carving out
    // a footer strip for our custom buttons.
    considerFooter(IDOK);
    considerFooter(IDCANCEL);
    considerFooter(ID_APPLY_NOW);
    considerFooter(IDC_ZM_DEFAULTS);

    // Preserve a small gap above the button strip.
    const int kFooterGap = 6;
    int maxTabBottom = footerTop - kFooterGap;
    if(maxTabBottom < layout->rcTab0.top + 50)
        maxTabBottom = layout->rcTab0.top + 50;

    HWND hTab = PropSheet_GetTabControl(sheet);
    if(hTab)
    {
        // Windows headers often define max/min macros. When that happens, a call like
        // std::max(a,b) can be macro-expanded into nonsense (e.g. std::(...)), which
        // MSVC reports as: "'(': illegal token on right side of '::'".
        //
        // Using the (std::max)(...) form prevents macro expansion while still calling
        // the standard library function.
        // Note: std::max is a function template that requires both arguments to have the same type.
        // RECT members are LONG, while cx/cy are int, so the subtraction can become LONG and break
        // template argument deduction ("no matching overloaded function").
        // Cast the computed size to int before passing it to std::max.
        const int newW = (std::max)(50, static_cast<int>(cx - layout->rcTab0.left - layout->tabRightMargin));
        const int newH = (std::max)(50, static_cast<int>(maxTabBottom - layout->rcTab0.top));
        SetWindowPos(hTab, NULL,
                     layout->rcTab0.left, layout->rcTab0.top,
                     newW, newH,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // 3) Resize the active page to the tab display area.
    ResizeActivePageToTab(sheet);

    // 4) Make sure footer buttons stay on top of the page.
    auto bringTop = [&](int id)
    {
        HWND h = GetDlgItem(sheet, id);
        if(h) SetWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    };
    bringTop(IDOK);
    bringTop(IDCANCEL);
    bringTop(ID_APPLY_NOW);
    bringTop(IDC_ZM_DEFAULTS);
}

static void EnableResizablePropertySheet(HWND sheet)
{
    // Capture the original client size *before* adding WS_THICKFRAME.
    // A thicker non-client border can shrink the client area enough to clip
    // the right-most buttons (especially Apply) on some DPI/theme combinations.
    RECT rcClientBefore = {};
    GetClientRect(sheet, &rcClientBefore);

    // Add resizable frame and reduce flicker.
    LONG_PTR style = GetWindowLongPtr(sheet, GWL_STYLE);
    style |= WS_THICKFRAME | WS_MAXIMIZEBOX | WS_CLIPCHILDREN;
    SetWindowLongPtr(sheet, GWL_STYLE, style);
    SetWindowPos(sheet, NULL, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    // If the client area got smaller, grow the window to restore the old client size.
    RECT rcClientAfter = {};
    GetClientRect(sheet, &rcClientAfter);

    const int oldCx = rcClientBefore.right - rcClientBefore.left;
    const int oldCy = rcClientBefore.bottom - rcClientBefore.top;
    const int newCx = rcClientAfter.right - rcClientAfter.left;
    const int newCy = rcClientAfter.bottom - rcClientAfter.top;

    int growW = oldCx - newCx;
    int growH = oldCy - newCy;
    if(growW < 0) growW = 0;
    if(growH < 0) growH = 0;

    if(growW != 0 || growH != 0)
    {
        RECT rcWnd = {};
        GetWindowRect(sheet, &rcWnd);
        const int wndW = rcWnd.right - rcWnd.left;
        const int wndH = rcWnd.bottom - rcWnd.top;
        SetWindowPos(sheet, NULL, 0, 0,
                     wndW + growW, wndH + growH,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // Capture initial layout metrics so we can anchor controls on resize.
    auto* layout = new ZM_SheetLayout();

    RECT rcWnd0 = {};
    GetWindowRect(sheet, &rcWnd0);
    layout->minTrack.cx = rcWnd0.right - rcWnd0.left;
    layout->minTrack.cy = rcWnd0.bottom - rcWnd0.top;

    GetClientRect(sheet, &layout->rcClient0);

    HWND hTab = PropSheet_GetTabControl(sheet);
    if(hTab)
    {
        GetChildRectClient(sheet, hTab, layout->rcTab0);
        layout->tabRightMargin = layout->rcClient0.right - layout->rcTab0.right;
        if(layout->tabRightMargin < 0) layout->tabRightMargin = 0;
        layout->tabBottomMargin = layout->rcClient0.bottom - layout->rcTab0.bottom;
        if(layout->tabBottomMargin < 0) layout->tabBottomMargin = 0;
    }

    HWND hOk = GetDlgItem(sheet, IDOK);
    if(hOk)
    {
        layout->haveOk = true;
        GetChildRectClient(sheet, hOk, layout->rcOk0);
    }

    HWND hCancel = GetDlgItem(sheet, IDCANCEL);
    if(hCancel)
    {
        layout->haveCancel = true;
        GetChildRectClient(sheet, hCancel, layout->rcCancel0);
    }

    // Ensure Apply exists. Some hosts (or custom sheet flags) can hide it.
    HWND hApply = GetDlgItem(sheet, ID_APPLY_NOW);
    if(!hApply && hCancel)
    {
        // Shift OK/Cancel left and create an Apply button in the vacated slot.
        const int w = layout->rcCancel0.right - layout->rcCancel0.left;
        const int h = layout->rcCancel0.bottom - layout->rcCancel0.top;

        int spacing = 6;
        if(layout->haveOk)
        {
            const int s = layout->rcCancel0.left - layout->rcOk0.right;
            if(s > 2) spacing = s;
        }

        const int shift = w + spacing;

        if(layout->haveOk)
        {
            SetWindowPos(hOk, NULL,
                         layout->rcOk0.left - shift, layout->rcOk0.top,
                         0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }

        SetWindowPos(hCancel, NULL,
                     layout->rcCancel0.left - shift, layout->rcCancel0.top,
                     0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

        hApply = CreateWindowEx(0, _T("BUTTON"), _T("Apply"),
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                layout->rcCancel0.left, layout->rcCancel0.top,
                                w, h,
                                sheet, (HMENU)ID_APPLY_NOW,
                                GetModuleHandle(NULL), NULL);

        if(hApply)
        {
            HFONT hFont = (HFONT)SendMessage(sheet, WM_GETFONT, 0, 0);
            if(hFont) SendMessage(hApply, WM_SETFONT, (WPARAM)hFont, TRUE);
        }

        // Re-capture moved button rects.
        if(layout->haveOk)
            GetChildRectClient(sheet, hOk, layout->rcOk0);
        GetChildRectClient(sheet, hCancel, layout->rcCancel0);
    }

    // Fallback: custom-hosted sheets may omit OK/Cancel entirely (and therefore Apply).
    // Create an Apply button anchored bottom-right (aligned with Defaults) so changes
    // can be applied without closing.
    if(!hApply)
    {
        int w = 110;
        int h = 24;
        int y = 0;

        if(layout->haveOk)
        {
            w = layout->rcOk0.right - layout->rcOk0.left;
            h = layout->rcOk0.bottom - layout->rcOk0.top;
            y = layout->rcOk0.top;
        }
        else if(layout->haveCancel)
        {
            w = layout->rcCancel0.right - layout->rcCancel0.left;
            h = layout->rcCancel0.bottom - layout->rcCancel0.top;
            y = layout->rcCancel0.top;
        }
        else
        {
            // Match Defaults placement fallback (bottom strip with an 8px margin).
            y = layout->rcClient0.bottom - h - 8;
        }

        // Ensure the button is wide enough for the label at the current DPI/font.
        {
            HFONT hFont = (HFONT)SendMessage(sheet, WM_GETFONT, 0, 0);
            HDC hdc = GetDC(sheet);
            if(hdc)
            {
                HGDIOBJ oldFont = NULL;
                if(hFont) oldFont = SelectObject(hdc, hFont);
                SIZE sz = {};
                const TCHAR* label = _T("Apply");
                GetTextExtentPoint32(hdc, label, (int)_tcslen(label), &sz);
                const int ideal = sz.cx + 24; // padding
                if(ideal > w) w = ideal;
                if(oldFont) SelectObject(hdc, oldFont);
                ReleaseDC(sheet, hdc);
            }
            if(w < 110) w = 110;
        }

        int x = layout->rcClient0.right - w - 8;
        if(x < 8) x = 8;

        hApply = CreateWindowEx(0, _T("BUTTON"), _T("Apply"),
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                x, y, w, h,
                                sheet, (HMENU)ID_APPLY_NOW,
                                GetModuleHandle(NULL), NULL);

        if(hApply)
        {
            HFONT hFont = (HFONT)SendMessage(sheet, WM_GETFONT, 0, 0);
            if(hFont) SendMessage(hApply, WM_SETFONT, (WPARAM)hFont, TRUE);
        }
    }

    if(hApply)
    {
        layout->haveApply = true;
        GetChildRectClient(sheet, hApply, layout->rcApply0);
    }

    // Compute margins (clamped) after any shifting/creation.
    if(layout->haveOk)
    {
        layout->okRightMargin = layout->rcClient0.right - layout->rcOk0.right;
        if(layout->okRightMargin < 0) layout->okRightMargin = 0;
        layout->okBottomMargin = layout->rcClient0.bottom - layout->rcOk0.bottom;
        if(layout->okBottomMargin < 0) layout->okBottomMargin = 0;
    }

    if(layout->haveCancel)
    {
        layout->cancelRightMargin = layout->rcClient0.right - layout->rcCancel0.right;
        if(layout->cancelRightMargin < 0) layout->cancelRightMargin = 0;
        layout->cancelBottomMargin = layout->rcClient0.bottom - layout->rcCancel0.bottom;
        if(layout->cancelBottomMargin < 0) layout->cancelBottomMargin = 0;
    }

    if(layout->haveApply)
    {
        layout->applyRightMargin = layout->rcClient0.right - layout->rcApply0.right;
        if(layout->applyRightMargin < 0) layout->applyRightMargin = 0;
        layout->applyBottomMargin = layout->rcClient0.bottom - layout->rcApply0.bottom;
        if(layout->applyBottomMargin < 0) layout->applyBottomMargin = 0;
    }

    // Create a Defaults button (left-anchored) if it doesn't exist.
    HWND hDefaults = GetDlgItem(sheet, IDC_ZM_DEFAULTS);
    if(!hDefaults)
    {
        int w = 80;
        int h = 24;
        int y = 0;

        if(layout->haveOk)
        {
            w = layout->rcOk0.right - layout->rcOk0.left;
            h = layout->rcOk0.bottom - layout->rcOk0.top;
            y = layout->rcOk0.top;
        }
        else if(layout->haveCancel)
        {
            w = layout->rcCancel0.right - layout->rcCancel0.left;
            h = layout->rcCancel0.bottom - layout->rcCancel0.top;
            y = layout->rcCancel0.top;
        }
        else
        {
            y = layout->rcClient0.bottom - h - 8;
        }

        int x = 8;
        if(hTab)
        {
            x = layout->rcTab0.left;
            if(x < 8) x = 8;
        }

        hDefaults = CreateWindowEx(0, _T("BUTTON"), _T("Defaults"),
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                   x, y, w, h,
                                   sheet, (HMENU)IDC_ZM_DEFAULTS,
                                   GetModuleHandle(NULL), NULL);

        if(hDefaults)
        {
            HFONT hFont = (HFONT)SendMessage(sheet, WM_GETFONT, 0, 0);
            if(hFont) SendMessage(hDefaults, WM_SETFONT, (WPARAM)hFont, TRUE);
        }
    }

    if(hDefaults)
    {
        layout->haveDefaults = true;
        GetChildRectClient(sheet, hDefaults, layout->rcDefaults0);
        layout->defaultsLeftMargin = layout->rcDefaults0.left;
        if(layout->defaultsLeftMargin < 0) layout->defaultsLeftMargin = 0;
        layout->defaultsBottomMargin = layout->rcClient0.bottom - layout->rcDefaults0.bottom;
        if(layout->defaultsBottomMargin < 0) layout->defaultsBottomMargin = 0;
    }

    // Some host/configurations can end up hiding the standard property-sheet
    // buttons entirely (e.g. PSH_NOBUTTONS-like behavior) while still creating
    // the underlying controls. We want a deterministic footer:
    //   [Defaults]                           [OK] [Cancel] [Apply]
    // So:
    //  - Ensure OK + Cancel + Apply exist (create if missing)
    //  - Force them visible
    //  - Place them on the same baseline as Defaults
    {
        UINT dpi = ZM_GetDpiForWindowSafe(sheet);
        if(dpi == 0) dpi = 96;
        const int margin   = ZM_ScaleIntForDpi(8, 96, dpi);
        const int spacing  = ZM_ScaleIntForDpi(6, 96, dpi);
        const int pad      = ZM_ScaleIntForDpi(24, 96, dpi);
        const int minH     = ZM_ScaleIntForDpi(24, 96, dpi);
        const int minWDef  = ZM_ScaleIntForDpi(80, 96, dpi);
        const int minWOk   = ZM_ScaleIntForDpi(80, 96, dpi);
        const int minWCan  = ZM_ScaleIntForDpi(80, 96, dpi);
        const int minWApp  = ZM_ScaleIntForDpi(110, 96, dpi);

        HFONT hFont = (HFONT)SendMessage(sheet, WM_GETFONT, 0, 0);

        // Baseline (y/height): prefer Defaults (we always create it), otherwise fall back.
        int btnY = layout->rcClient0.bottom - minH - margin;
        int btnH = minH;
        if(hDefaults)
        {
            RECT r = {};
            GetChildRectClient(sheet, hDefaults, r);
            const int h = r.bottom - r.top;
            if(h > 0) btnH = h;
            btnY = r.top;
        }

        // Ensure Defaults is aligned to the computed baseline and wide enough.
        if(hDefaults)
        {
            const int wDef = MeasureButtonWidth(sheet, hFont, _T("Defaults"), minWDef, pad);

            int xDef = margin;
            if(hTab)
            {
                xDef = layout->rcTab0.left;
                if(xDef < margin) xDef = margin;
            }

            SetWindowPos(hDefaults, HWND_TOP,
                         xDef, btnY,
                         wDef, btnH,
                         SWP_NOACTIVATE);
            ShowWindow(hDefaults, SW_SHOW);
            if(hFont) SendMessage(hDefaults, WM_SETFONT, (WPARAM)hFont, TRUE);

            layout->haveDefaults = true;
            GetChildRectClient(sheet, hDefaults, layout->rcDefaults0);
            layout->defaultsLeftMargin = layout->rcDefaults0.left;
            if(layout->defaultsLeftMargin < 0) layout->defaultsLeftMargin = 0;
            layout->defaultsBottomMargin = layout->rcClient0.bottom - layout->rcDefaults0.bottom;
            if(layout->defaultsBottomMargin < 0) layout->defaultsBottomMargin = 0;
        }

        // Ensure Apply exists + is visible.
        HWND hApply2 = GetDlgItem(sheet, ID_APPLY_NOW);
        if(!hApply2)
        {
            hApply2 = CreateWindowEx(0, _T("BUTTON"), _T("Apply"),
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                     0, 0, minWApp, btnH,
                                     sheet, (HMENU)ID_APPLY_NOW,
                                     GetModuleHandle(NULL), NULL);
            if(hApply2 && hFont) SendMessage(hApply2, WM_SETFONT, (WPARAM)hFont, TRUE);
        }
        else
        {
            SetWindowText(hApply2, _T("Apply"));
            ShowWindow(hApply2, SW_SHOW);
            if(hFont) SendMessage(hApply2, WM_SETFONT, (WPARAM)hFont, TRUE);
        }

        // Ensure Cancel exists + is visible.
        HWND hCancel2 = GetDlgItem(sheet, IDCANCEL);
        if(!hCancel2)
        {
            hCancel2 = CreateWindowEx(0, _T("BUTTON"), _T("Cancel"),
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                      0, 0, minWCan, btnH,
                                      sheet, (HMENU)IDCANCEL,
                                      GetModuleHandle(NULL), NULL);
            if(hCancel2 && hFont) SendMessage(hCancel2, WM_SETFONT, (WPARAM)hFont, TRUE);
        }
        else
        {
            SetWindowText(hCancel2, _T("Cancel"));
            ShowWindow(hCancel2, SW_SHOW);
            if(hFont) SendMessage(hCancel2, WM_SETFONT, (WPARAM)hFont, TRUE);
        }

        // Ensure OK exists + is visible.
        HWND hOk2 = GetDlgItem(sheet, IDOK);
        if(!hOk2)
        {
            hOk2 = CreateWindowEx(0, _T("BUTTON"), _T("OK"),
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                  0, 0, minWOk, btnH,
                                  sheet, (HMENU)IDOK,
                                  GetModuleHandle(NULL), NULL);
            if(hOk2 && hFont) SendMessage(hOk2, WM_SETFONT, (WPARAM)hFont, TRUE);
        }
        else
        {
            SetWindowText(hOk2, _T("OK"));
            ShowWindow(hOk2, SW_SHOW);
            if(hFont) SendMessage(hOk2, WM_SETFONT, (WPARAM)hFont, TRUE);
        }

        // Place right-aligned buttons: [OK] [Cancel] [Apply]
        if(hApply2)
        {
            const int wApply = MeasureButtonWidth(sheet, hFont, _T("Apply"), minWApp, pad);
            // NOTE: std::max is a function template; both arguments must have the same type.
            // RECT members are LONG, while our layout values are int. Cast the computed expression
            // to int before calling (std::max)(...) to avoid template deduction failures on MSVC.
            const int xApply = (std::max)(margin, static_cast<int>(layout->rcClient0.right - margin - wApply));
            SetWindowPos(hApply2, HWND_TOP,
                         xApply, btnY,
                         wApply, btnH,
                         SWP_NOACTIVATE);

            layout->haveApply = true;
            GetChildRectClient(sheet, hApply2, layout->rcApply0);
            layout->applyRightMargin = layout->rcClient0.right - layout->rcApply0.right;
            if(layout->applyRightMargin < 0) layout->applyRightMargin = 0;
            layout->applyBottomMargin = layout->rcClient0.bottom - layout->rcApply0.bottom;
            if(layout->applyBottomMargin < 0) layout->applyBottomMargin = 0;

            int xLeftOfApply = xApply;

            if(hCancel2)
            {
                const int wCancel = MeasureButtonWidth(sheet, hFont, _T("Cancel"), minWCan, pad);
                int xCancel = xLeftOfApply - spacing - wCancel;
                if(xCancel < margin) xCancel = margin;
                SetWindowPos(hCancel2, HWND_TOP,
                             xCancel, btnY,
                             wCancel, btnH,
                             SWP_NOACTIVATE);

                layout->haveCancel = true;
                GetChildRectClient(sheet, hCancel2, layout->rcCancel0);
                layout->cancelRightMargin = layout->rcClient0.right - layout->rcCancel0.right;
                if(layout->cancelRightMargin < 0) layout->cancelRightMargin = 0;
                layout->cancelBottomMargin = layout->rcClient0.bottom - layout->rcCancel0.bottom;
                if(layout->cancelBottomMargin < 0) layout->cancelBottomMargin = 0;

                xLeftOfApply = xCancel;
            }

            if(hOk2)
            {
                const int wOk = MeasureButtonWidth(sheet, hFont, _T("OK"), minWOk, pad);
                int xOk = xLeftOfApply - spacing - wOk;
                if(xOk < margin) xOk = margin;
                SetWindowPos(hOk2, HWND_TOP,
                             xOk, btnY,
                             wOk, btnH,
                             SWP_NOACTIVATE);

                layout->haveOk = true;
                GetChildRectClient(sheet, hOk2, layout->rcOk0);
                layout->okRightMargin = layout->rcClient0.right - layout->rcOk0.right;
                if(layout->okRightMargin < 0) layout->okRightMargin = 0;
                layout->okBottomMargin = layout->rcClient0.bottom - layout->rcOk0.bottom;
                if(layout->okBottomMargin < 0) layout->okBottomMargin = 0;
            }
        }
    }

    SetProp(sheet, kZmCfgPropLayout, (HANDLE)layout);

    LayoutPropertySheet(sheet);
}


static ZM_ConfigUiModel* gActiveConfigModel = nullptr;

static LRESULT CALLBACK ZM_ConfigSheetWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto oldProc = (WNDPROC)GetProp(hwnd, kZmCfgPropOldProc);
    auto* model  = (ZM_ConfigUiModel*)GetProp(hwnd, kZmCfgPropModel);

    if(oldProc == nullptr)
        return DefWindowProc(hwnd, msg, wParam, lParam);

    if(msg == UWM_ZM_CFG_POSTINIT)
    {
        auto* layout = GetSheetLayout(hwnd);
        if(layout && !layout->didInitialGrow)
        {
            // Temporarily treat this as a user resize so WM_WINDOWPOSCHANGING
            // can't let the property-sheet proc veto our size.
            layout->inUserSizeMove = true;

            RECT rcWnd = {};
            GetWindowRect(hwnd, &rcWnd);
            const int w = rcWnd.right - rcWnd.left;
            const int h = rcWnd.bottom - rcWnd.top;
            const int newH = h + (h / 4); // +25%

            SetWindowPos(hwnd, NULL, 0, 0, w, newH,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

            layout->inUserSizeMove = false;

            // Update min track size to this grown size.
            GetWindowRect(hwnd, &rcWnd);
            layout->minTrack.cx = rcWnd.right - rcWnd.left;
            layout->minTrack.cy = rcWnd.bottom - rcWnd.top;

            layout->didInitialGrow = true;
        }

        LayoutPropertySheet(hwnd);
        return 0;
    }

    if(msg == WM_GETMINMAXINFO)
    {
        // Let the original proc fill in default min/max values, then clamp our min size.
        LRESULT res = CallWindowProc(oldProc, hwnd, msg, wParam, lParam);

        auto* layout = GetSheetLayout(hwnd);
        if(layout)
        {
            auto* mmi = reinterpret_cast<LPMINMAXINFO>(lParam);
            if(mmi)
            {
                mmi->ptMinTrackSize.x = layout->minTrack.cx;
                mmi->ptMinTrackSize.y = layout->minTrack.cy;
            }
        }

        return res;
    }

    if(msg == WM_ENTERSIZEMOVE)
    {
        auto* layout = GetSheetLayout(hwnd);
        if(layout) layout->inUserSizeMove = true;
    }

    if(msg == WM_EXITSIZEMOVE)
    {
        auto* layout = GetSheetLayout(hwnd);
        if(layout) layout->inUserSizeMove = false;
    }

    if(msg == WM_WINDOWPOSCHANGING)
    {
        // Some versions of the property-sheet implementation aggressively force a fixed size,
        // even if you add WS_THICKFRAME (you'll get the sizing cursor but the dialog won't budge).
        //
        // When the user is actively resizing, keep the requested cx/cy instead of letting the
        // original proc veto it.
        auto* layout = GetSheetLayout(hwnd);
        const bool inUserResize = (layout && layout->inUserSizeMove);
        WINDOWPOS desired = {};
        if(inUserResize)
        {
            auto* wp = reinterpret_cast<LPWINDOWPOS>(lParam);
            if(wp)
                desired = *wp;
        }

        LRESULT res = CallWindowProc(oldProc, hwnd, msg, wParam, lParam);

        if(inUserResize)
        {
            auto* wp = reinterpret_cast<LPWINDOWPOS>(lParam);
            if(wp)
            {
                // Restore the user's requested size/move if it was vetoed.
                if((desired.flags & SWP_NOSIZE) == 0)
                {
                    wp->flags &= ~SWP_NOSIZE;
                    wp->cx = desired.cx;
                    wp->cy = desired.cy;
                }
                if((desired.flags & SWP_NOMOVE) == 0)
                {
                    wp->flags &= ~SWP_NOMOVE;
                    wp->x = desired.x;
                    wp->y = desired.y;
                }
            }
        }

        return res;
    }

    if(msg == WM_COMMAND)
    {
        const int id = LOWORD(wParam);
        const int code = HIWORD(wParam);

        if(id == IDC_ZM_DEFAULTS && code == BN_CLICKED)
        {
            ApplyDefaultsToAllTabs(hwnd, model);
            return 0;
        }

        if(id == ID_APPLY_NOW)
        {
            // Explicit Apply handling so we can attach "Refresh" behavior.
            // PSM_APPLY drives normal property-sheet apply semantics (PSN_APPLY, validation, etc.).
            BOOL ret = (BOOL)SendMessage(hwnd, PSM_APPLY, 0, 0);

            HWND hApply = GetDlgItem(hwnd, ID_APPLY_NOW);
            const bool applySucceeded = (ret != FALSE) || (hApply != NULL && IsWindowEnabled(hApply) == FALSE);

            if(model && applySucceeded)
            {
                if(!PersistConfig(&model->matrix, model->refreshTime, model->priorityClass, model->configFilePath.c_str(), model->currentDpi))
                {
                    MessageBox(hwnd,
                               _T("Failed to save configuration file."),
                               _T("ZMatrix Configuration"),
                               MB_OK | MB_ICONERROR | MB_TOPMOST);

                    // Mark the current page dirty so Apply can be clicked again.
                    HWND hPage = PropSheet_GetCurrentPageHwnd(hwnd);
                    if(hPage)
                        PropSheet_Changed(hwnd, hPage);
                }
                else
                {
                    model->appliedOnce = true;

                    // Ask the running app to reload this config file.
                    if(model->owner && model->msgApplyConfig)
                        SendMessage(model->owner, model->msgApplyConfig, 0, (LPARAM)model->configFilePath.c_str());
                }
            }

            return 0;
        }

        // Some configurations hide the standard sheet buttons; when we create our
        // own Cancel button we still want the property sheet to close reliably.
        if(id == IDCANCEL && code == BN_CLICKED)
        {
            PropSheet_PressButton(hwnd, PSBTN_CANCEL);
            return 0;
        }

        // Likewise for OK if a host hid/omitted the standard one and we created our own.
        if(id == IDOK && code == BN_CLICKED)
        {
            PropSheet_PressButton(hwnd, PSBTN_OK);
            return 0;
        }
    }

    if(msg == WM_SIZE)
    {
        LRESULT res = CallWindowProc(oldProc, hwnd, msg, wParam, lParam);
        LayoutPropertySheet(hwnd);
        return res;
    }

    if(msg == WM_NOTIFY)
    {
        LPNMHDR hdr = (LPNMHDR)lParam;
        LRESULT res = CallWindowProc(oldProc, hwnd, msg, wParam, lParam);
        if(hdr && hdr->code == TCN_SELCHANGE)
        {
            ResizeActivePageToTab(hwnd);
        }
        return res;
    }

    LRESULT res = CallWindowProc(oldProc, hwnd, msg, wParam, lParam);

    if(msg == WM_NCDESTROY)
    {
        auto* layout = reinterpret_cast<ZM_SheetLayout*>(RemoveProp(hwnd, kZmCfgPropLayout));
        delete layout;
        RemoveProp(hwnd, kZmCfgPropOldProc);
        RemoveProp(hwnd, kZmCfgPropModel);
    }

    return res;
}

static int CALLBACK ZM_ConfigSheetCallback(HWND hwnd, UINT msg, LPARAM lParam)
{
    (void)lParam;

    if(msg == PSCB_INITIALIZED)
    {
        // Store the active model pointer on the sheet window.
        if(gActiveConfigModel)
            SetProp(hwnd, kZmCfgPropModel, (HANDLE)gActiveConfigModel);

        // Subclass the property sheet so we can run post-apply logic.
        WNDPROC oldProc = (WNDPROC)SetWindowLongPtr(hwnd, GWLP_WNDPROC, (LONG_PTR)ZM_ConfigSheetWndProc);
        SetProp(hwnd, kZmCfgPropOldProc, (HANDLE)oldProc);

        // Enable resizing + capture layout metrics.
        EnableResizablePropertySheet(hwnd);

        // Finish sizing/layout after the property sheet has completed its internal
        // initialization/layout pass. This avoids the common-controls property sheet
        // resizing itself *after* PSCB_INITIALIZED and undoing our work.
        PostMessage(hwnd, UWM_ZM_CFG_POSTINIT, 0, 0);

        // Ensure the Apply label matches the requested button set (only if present).
        if(GetDlgItem(hwnd, ID_APPLY_NOW))
            SetDlgItemText(hwnd, ID_APPLY_NOW, _T("Apply"));

    }

    return 0;
}
bool ZM_LaunchConfigUi(HWND owner, const _TCHAR* configFilePath, const _TCHAR* title)
{
    if(configFilePath == nullptr)
        return false;

    // Ensure the common controls we rely on (property sheet, trackbar, etc.) are initialized.
    INITCOMMONCONTROLSEX icc = { sizeof(INITCOMMONCONTROLSEX) };
    icc.dwICC = ICC_WIN95_CLASSES | ICC_BAR_CLASSES | ICC_TAB_CLASSES;
    InitCommonControlsEx(&icc);

    ZM_ConfigUiModel model;
    model.configFilePath = configFilePath;
    model.currentDpi = ZM_GetDpiForWindowSafe(owner);
    if(model.currentDpi == 0) model.currentDpi = 96;
    model.owner = owner;
    model.msgApplyConfig = RegisterWindowMessage(UWM_ZM_CONFIG_APPLY_ID);

    // Load current settings from disk into the working copy.
    if(!ApplyConfig(&model.matrix, model.refreshTime, model.priorityClass, configFilePath, model.currentDpi))
    {
        MessageBox(owner,
                   _T("Failed to load configuration file.\n\n")
                   _T("The file may be missing or unreadable."),
                   title ? title : _T("ZMatrix Configuration"),
                   MB_OK | MB_ICONERROR | MB_TOPMOST);
        return false;
    }

    HINSTANCE hInst = GetModuleHandle(NULL);

    PROPSHEETPAGE psp[4] = {};
    psp[0].dwSize = sizeof(PROPSHEETPAGE);
    psp[0].dwFlags = PSP_USETITLE;
    psp[0].hInstance = hInst;
    psp[0].pszTemplate = MAKEINTRESOURCE(IDD_ZM_CONFIG_GENERAL);
    psp[0].pfnDlgProc = ZM_GeneralPageProc;
    psp[0].pszTitle = _T("General");
    psp[0].lParam = (LPARAM)&model;

    psp[1].dwSize = sizeof(PROPSHEETPAGE);
    psp[1].dwFlags = PSP_USETITLE;
    psp[1].hInstance = hInst;
    psp[1].pszTemplate = MAKEINTRESOURCE(IDD_ZM_CONFIG_TEXT);
    psp[1].pfnDlgProc = ZM_TextPageProc;
    psp[1].pszTitle = _T("Text");
    psp[1].lParam = (LPARAM)&model;

    psp[2].dwSize = sizeof(PROPSHEETPAGE);
    psp[2].dwFlags = PSP_USETITLE;
    psp[2].hInstance = hInst;
    psp[2].pszTemplate = MAKEINTRESOURCE(IDD_ZM_CONFIG_COLORS);
    psp[2].pfnDlgProc = ZM_ColorsPageProc;
    psp[2].pszTitle = _T("Colors");
    psp[2].lParam = (LPARAM)&model;

    psp[3].dwSize = sizeof(PROPSHEETPAGE);
    psp[3].dwFlags = PSP_USETITLE;
    psp[3].hInstance = hInst;
    psp[3].pszTemplate = MAKEINTRESOURCE(IDD_ZM_CONFIG_SPECIALTEXT);
    psp[3].pfnDlgProc = ZM_SpecialTextPageProc;
    psp[3].pszTitle = _T("Special Text");
    psp[3].lParam = (LPARAM)&model;

    PROPSHEETHEADER psh = {};
    psh.dwSize = sizeof(PROPSHEETHEADER);
    // PSH_NOBUTTONS is not a public Win32 flag (and is not present in modern
    // Windows SDK headers). We keep full control of the footer/buttons via
    // our sheet subclassing/layout logic, so we don't rely on any nonstandard
    // flag here.
    psh.dwFlags = PSH_PROPSHEETPAGE | PSH_NOCONTEXTHELP | PSH_USECALLBACK;
    psh.hwndParent = owner;
    psh.hInstance = hInst;
    psh.pszCaption = title ? title : _T("ZMatrix Configuration");
    psh.nPages = (UINT)(sizeof(psp) / sizeof(psp[0]));
    psh.ppsp = psp;
    psh.pfnCallback = ZM_ConfigSheetCallback;

    gActiveConfigModel = &model;
    INT_PTR ret = PropertySheet(&psh);
    gActiveConfigModel = nullptr;
    if(ret != IDOK)
    {
        // If the user clicked Apply at least once, we keep the last applied
        // state even if they later Cancel/close the dialog.
        return model.appliedOnce;
    }

    // Persist the edited working copy back to disk.
    if(!PersistConfig(&model.matrix, model.refreshTime, model.priorityClass, configFilePath, model.currentDpi))
    {
        MessageBox(owner,
                   _T("Failed to save configuration file."),
                   title ? title : _T("ZMatrix Configuration"),
                   MB_OK | MB_ICONERROR | MB_TOPMOST);
        return false;
    }

    // OK should also refresh the running app (mirrors Apply's behavior, but closes the dialog).
    if(model.owner && model.msgApplyConfig)
        SendMessage(model.owner, model.msgApplyConfig, 0, (LPARAM)model.configFilePath.c_str());

    return true;
}
