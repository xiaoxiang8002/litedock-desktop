#pragma once

#include <string>

namespace litedock {

struct LunarDate {
    bool valid = false;
    int lunarYear = 0;        // 1901..2100
    int lunarMonth = 0;       // 1..12
    int lunarDay = 0;         // 1..30
    bool isLeapMonth = false;
    std::wstring ganZhi;      // e.g. L"丙午"
    std::wstring zodiac;      // e.g. L"马"
    std::wstring monthText;   // e.g. L"正月", L"十月", L"冬月", L"腊月", L"闰六月"
    std::wstring dayText;     // e.g. L"初一"..L"三十"
    std::wstring festival;    // e.g. L"春节", L"元宵", L"端午", L"七夕", L"中元", L"中秋", L"重阳", L"腊八", L"小年", L"除夕"
    std::wstring cellLabel;   // festival > (lunarDay == 1 ? monthText : dayText)
    bool isFestival = false;
    bool isMonthStart = false;
};

LunarDate SolarToLunar(int year, int month, int day);
std::wstring FormatLunarHeader(const LunarDate& d);

}  // namespace litedock
