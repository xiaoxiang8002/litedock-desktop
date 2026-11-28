#include "pch.h"

#include "core/LunarCalendar.h"

namespace litedock {

namespace {

// Verified bit-for-bit against .NET System.Globalization.ChineseLunisolarCalendar (1901..2100).
// bits 0..3   : leapMonth (0 = none, 1..12 = leap month number)
// bits 4..15  : bit (4 + m - 1) is 1 if regular lunar month m (1..12) has 30 days, else 29
// bit  16     : 1 if the leap month has 30 days, else 29
constexpr uint32_t kLunarYearInfo[200] = {
    0x07520, 0x0EA50, 0x0B2A5, 0x064B0, 0x0A9B0, 0x1AA64, 0x056A0, 0x0B590, 0x0BAA2, 0x07520, // 1901
    0x0DA56, 0x0B250, 0x0A4B0, 0x1A4B5, 0x02AD0, 0x056B0, 0x05B52, 0x0DA90, 0x1E927, 0x0E920, // 1911
    0x0D250, 0x0D2D5, 0x0A560, 0x02B60, 0x1AD54, 0x06D40, 0x0EA90, 0x0F4A2, 0x0E920, 0x06A66, // 1921
    0x052B0, 0x0A570, 0x19565, 0x0B5A0, 0x06D40, 0x17613, 0x07490, 0x1B137, 0x0A930, 0x052B0, // 1931
    0x151B6, 0x0AAD0, 0x056A0, 0x1DA54, 0x0BA40, 0x0B490, 0x0D4B2, 0x0A950, 0x0AAD7, 0x05360, // 1941
    0x0AAD0, 0x1ACA5, 0x05B20, 0x0DA50, 0x1EA23, 0x0D4A0, 0x05958, 0x0A970, 0x05560, 0x05756, // 1951
    0x0AD50, 0x06D20, 0x07554, 0x0EA50, 0x064A0, 0x064F3, 0x0A9B0, 0x0ADA7, 0x056A0, 0x0B690, // 1961
    0x0BB25, 0x0B520, 0x0B250, 0x0B2B4, 0x0A4B0, 0x0AAB8, 0x02AD0, 0x056D0, 0x15A96, 0x0DA90, // 1971
    0x0D920, 0x0E954, 0x0D250, 0x0E4DA, 0x0A560, 0x02B60, 0x02F56, 0x06D50, 0x0EA90, 0x0F525, // 1981
    0x0E920, 0x0D260, 0x052E3, 0x0A570, 0x0AD68, 0x035A0, 0x06D50, 0x0B695, 0x07490, 0x06930, // 1991
    0x0A9B4, 0x052B0, 0x0A5B0, 0x0AAE2, 0x056A0, 0x0DD57, 0x0BA40, 0x0B490, 0x0D535, 0x0A950, // 2001
    0x052D0, 0x055D4, 0x0AB50, 0x0BAA9, 0x05D20, 0x0DA50, 0x1E8A6, 0x0D4A0, 0x0C950, 0x0A9E4, // 2011
    0x05560, 0x0AB50, 0x0ADA2, 0x06D20, 0x07656, 0x07250, 0x064B0, 0x06575, 0x0CAB0, 0x055A0, // 2021
    0x056E3, 0x0B690, 0x0F52B, 0x0B520, 0x0B250, 0x1D0B6, 0x0A4B0, 0x04AB0, 0x02BB5, 0x05AD0, // 2031
    0x0B6A0, 0x0DAA2, 0x0D920, 0x0EA57, 0x0D250, 0x0A550, 0x1A4D5, 0x04B60, 0x05B50, 0x16D23, // 2041
    0x0EC90, 0x0F928, 0x0E920, 0x0D260, 0x15166, 0x0A570, 0x04D60, 0x13654, 0x07550, 0x07490, // 2051
    0x074B3, 0x06930, 0x0AAB7, 0x052B0, 0x0A5B0, 0x0ABA5, 0x056A0, 0x0B650, 0x0BAA4, 0x0B4A0, // 2061
    0x0D958, 0x0A950, 0x052D0, 0x056D6, 0x0AB50, 0x05AA0, 0x05D54, 0x0DA50, 0x0D4A0, 0x0E4D3, // 2071
    0x0C960, 0x0CCE7, 0x05560, 0x0AB50, 0x1AD25, 0x06D20, 0x0EA50, 0x072A4, 0x064B0, 0x06978, // 2081
    0x04AB0, 0x055B0, 0x15566, 0x0B6A0, 0x07520, 0x0B954, 0x0B250, 0x0A8B0, 0x0A4F2, 0x04AB0, // 2091
};

constexpr int DaysFromCivil(int y, int m, int d) noexcept {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * (m + (m > 2 ? -3 : 9)) + 2u) / 5u + static_cast<unsigned>(d) - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + static_cast<int>(doe) - 719468;
}

constexpr int LeapMonth(int y) noexcept {
    return static_cast<int>(kLunarYearInfo[y - 1901] & 0xFu);
}

constexpr int LeapDays(int y) noexcept {
    if (LeapMonth(y) == 0) return 0;
    return ((kLunarYearInfo[y - 1901] >> 16) & 1u) ? 30 : 29;
}

constexpr int MonthDays(int y, int m) noexcept {
    return ((kLunarYearInfo[y - 1901] >> (4 + m - 1)) & 1u) ? 30 : 29;
}

constexpr int YearDays(int y) noexcept {
    int sum = LeapDays(y);
    for (int m = 1; m <= 12; ++m) {
        sum += MonthDays(y, m);
    }
    return sum;
}

std::wstring FormatLunarDayText(int day) {
    static constexpr const wchar_t* kDigits[10] = {
        L"日", L"一", L"二", L"三", L"四", L"五", L"六", L"七", L"八", L"九",
    };
    if (day == 10) return L"初十";
    if (day == 20) return L"二十";
    if (day == 30) return L"三十";
    if (day >= 1 && day <= 9) return std::wstring(L"初") + kDigits[day];
    if (day >= 11 && day <= 19) return std::wstring(L"十") + kDigits[day % 10];
    if (day >= 21 && day <= 29) return std::wstring(L"廿") + kDigits[day % 10];
    return L"";
}

}  // namespace

LunarDate SolarToLunar(int year, int month, int day) {
    if (month < 1 || month > 12 || day < 1 || day > 31) {
        return {};
    }

    int offset = DaysFromCivil(year, month, day) - DaysFromCivil(1901, 2, 19);
    if (offset < 0) {
        return {};
    }

    int lunarYear = 1901;
    while (lunarYear <= 2100) {
        const int yDays = YearDays(lunarYear);
        if (offset < yDays) break;
        offset -= yDays;
        ++lunarYear;
    }
    if (lunarYear > 2100) {
        return {};
    }

    const int leapMonth = LeapMonth(lunarYear);
    int lunarMonth = 1;
    bool isLeapMonth = false;
    for (int m = 1; m <= 12; ++m) {
        const int md = MonthDays(lunarYear, m);
        if (offset < md) {
            lunarMonth = m;
            isLeapMonth = false;
            break;
        }
        offset -= md;
        if (leapMonth == m) {
            const int ld = LeapDays(lunarYear);
            if (offset < ld) {
                lunarMonth = m;
                isLeapMonth = true;
                break;
            }
            offset -= ld;
        }
    }

    const int lunarDay = offset + 1;

    static constexpr const wchar_t* kTianGan[10] = {
        L"甲", L"乙", L"丙", L"丁", L"戊", L"己", L"庚", L"辛", L"壬", L"癸",
    };
    static constexpr const wchar_t* kDiZhi[12] = {
        L"子", L"丑", L"寅", L"卯", L"辰", L"巳", L"午", L"未", L"申", L"酉", L"戌", L"亥",
    };
    static constexpr const wchar_t* kZodiac[12] = {
        L"鼠", L"牛", L"虎", L"兔", L"龙", L"蛇", L"马", L"羊", L"猴", L"鸡", L"狗", L"猪",
    };
    static constexpr const wchar_t* kMonthNames[12] = {
        L"正月", L"二月", L"三月", L"四月", L"五月", L"六月",
        L"七月", L"八月", L"九月", L"十月", L"冬月", L"腊月",
    };

    const int idx60 = ((lunarYear - 4) % 60 + 60) % 60;

    LunarDate out;
    out.valid = true;
    out.lunarYear = lunarYear;
    out.lunarMonth = lunarMonth;
    out.lunarDay = lunarDay;
    out.isLeapMonth = isLeapMonth;
    out.ganZhi = std::wstring(kTianGan[idx60 % 10]) + kDiZhi[idx60 % 12];
    out.zodiac = kZodiac[idx60 % 12];
    out.monthText = std::wstring(isLeapMonth ? L"闰" : L"") + kMonthNames[lunarMonth - 1];
    out.dayText = FormatLunarDayText(lunarDay);

    if (!isLeapMonth) {
        if (lunarMonth == 1 && lunarDay == 1) out.festival = L"春节";
        else if (lunarMonth == 1 && lunarDay == 15) out.festival = L"元宵";
        else if (lunarMonth == 5 && lunarDay == 5) out.festival = L"端午";
        else if (lunarMonth == 7 && lunarDay == 7) out.festival = L"七夕";
        else if (lunarMonth == 7 && lunarDay == 15) out.festival = L"中元";
        else if (lunarMonth == 8 && lunarDay == 15) out.festival = L"中秋";
        else if (lunarMonth == 9 && lunarDay == 9) out.festival = L"重阳";
        else if (lunarMonth == 12 && lunarDay == 8) out.festival = L"腊八";
        else if (lunarMonth == 12 && lunarDay == 23) out.festival = L"小年";
        else if (lunarMonth == 12 && lunarDay == MonthDays(lunarYear, 12)) out.festival = L"除夕";
    }

    out.isFestival = !out.festival.empty();
    out.isMonthStart = (lunarDay == 1);
    out.cellLabel = out.isFestival ? out.festival : (out.isMonthStart ? out.monthText : out.dayText);
    return out;
}

std::wstring FormatLunarHeader(const LunarDate& d) {
    if (!d.valid) return L"";
    std::wstring s = L"农历 " + d.ganZhi + d.zodiac + L"年 " + d.monthText + d.dayText;
    if (d.isFestival) {
        s += L" " + d.festival;
    }
    return s;
}

}  // namespace litedock
