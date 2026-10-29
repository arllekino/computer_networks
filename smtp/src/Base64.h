#pragma once

#include <string>

class Base64
{
public:
    static std::string Encode(const std::string& data)
    {
        return Encode(reinterpret_cast<const unsigned char*>(data.data()), data.size());
    }

    static std::string Encode(const unsigned char* data, size_t size)
    {
        std::string result;
        result.reserve((size + 2) / 3 * 4);

        size_t i = 0;
        for (; i + 2 < size; i += 3)
        {
            unsigned int triple = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
            result += kAlphabet[(triple >> 18) & 0x3F];
            result += kAlphabet[(triple >> 12) & 0x3F];
            result += kAlphabet[(triple >> 6) & 0x3F];
            result += kAlphabet[triple & 0x3F];
        }

        size_t rest = size - i;
        if (rest == 1)
        {
            unsigned int triple = data[i] << 16;
            result += kAlphabet[(triple >> 18) & 0x3F];
            result += kAlphabet[(triple >> 12) & 0x3F];
            result += "==";
        }
        else if (rest == 2)
        {
            unsigned int triple = (data[i] << 16) | (data[i + 1] << 8);
            result += kAlphabet[(triple >> 18) & 0x3F];
            result += kAlphabet[(triple >> 12) & 0x3F];
            result += kAlphabet[(triple >> 6) & 0x3F];
            result += '=';
        }
        return result;
    }

private:
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
};
