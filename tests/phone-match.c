// Keypad matching and number comparison. Needs only a C compiler.
#include "../native/phone/phone.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static bool name(const char *digits, const char *name) { return phone_matches(digits, name, ""); }
static bool number(const char *digits, const char *number) { return phone_matches(digits, "", number); }
static bool same(const char *a, const char *b)
{
    bool r = phone_same_number(a, b);
    assert(r == phone_same_number(b, a));
    return r;
}

int main(void)
{
    assert(name(NULL, "") && name("", "Alex"));
    assert(name("253", "Alex") && name("2539", "ALEX") && !name("539", "Alex"));
    assert(name("253", "Maria Alex") && name("2539", "Jo-Alex"));
    assert(!name("25399", "Alex") && !name("2", "") && !name("0", "Alex"));
    assert(name("6274", "O'Brien") && name("2743", "O'Brien") && name("6279266", "Mary Ann O Brien"));
    assert(name("3", "\u00c9lise") && name("35473", "\u00e9lise") && name("35473", "E\u0301lise"));
    assert(!name("5473", "E\u0301lise")); // The accent is no space between words.
    assert(name("6877", "M\u00fc\u00dfs") && name("56", "\u0141\u00f3d\u017a") && name("78", "\u0218tefan"));
    assert(name("8294", "Taxi 24") && name("24", "Taxi 24") && name("829424", "Taxi 24"));
    assert(!name("2", "\u0410\u043d\u043d\u0430") && name("2", "\u0410\u043d\u043d\u0430 B"));
    assert(!name("0", "\xb0") && !name("2", "\xe1\x81x") && !name("2", "\xff\xc3") && !name("2", "\xe2\x82") && !name("2", "\xc3"));

    // As many presses as in a text, and any of them on the way there. 0 is a space.
    assert(name("25553399", "Alex") && name("2555339", "Alex") && !name("255533999", "Alex") && !name("2555333", "Alex"));
    assert(name("99966677755", "York") && name("9", "York") && name("99", "York") && name("999", "York") && !name("9999", "York"));
    assert(name("5553333", "Leeds") && name("555333337777", "Leeds") && !name("555333333", "Leeds"));
    assert(name("6662277744433", "O'Brien") && name("2539066", "Alex Morgan") && name("2555339906666", "Alex Morgan") && !name("25066", "Alex Morgan"));
    assert(name("9675", "York") && name("96750", "York") && !name("967509", "York") && name("999666777550", "York"));

    assert(number("253", "+44 7725 300900") && number("0123", "(01) 23") && !number("253", "25 4"));
    assert(number("+44", "+44 77") && !number("2", "") && number("9", "0009") && !number("99", "9"));

    assert(same("07700 900123", "+44 7700-900123") && same("07700900123", "00447700900123"));
    assert(same("07700900123", "447700900123") && same("+15551234567", "(555) 123-4567"));
    assert(same("15551234567", "555.123.4567") && same("0612345678", "+390612345678"));
    assert(same("0470123456", "+32470123456") && same("+4512345678", "12345678"));
    assert(same("06 20 1234567", "+36201234567") && same("112", "112"));
    assert(!same("+447700900123", "+337700900123") && !same("07700900123", "07700900124"));
    assert(!same("5551234", "2125551234") && !same("112", "+44112") && !same("12345", "+4412345"));
    assert(!same("", "") && !same("", "1") && !same("+", "+"));
    assert(same("PayPal", "PayPal") && !same("PayPal", "Paypal") && !same("O2", "2"));
    assert(same("*100#", "*100#") && !same("*100#", "100"));
    assert(!same("1234567890123456789012345678901234567890", "1"));

    assert(phone_name_order("Alex", "alex") < 0 && !phone_name_order("Alex", "Alex"));
    assert(phone_name_order("\u00c9lise", "Eve") < 0 && phone_name_order("Zed", "\u00c9lise") > 0);
    assert(phone_name_order("Al", "Alex") < 0 && phone_name_order("Zoe", "\u0410\u043d\u043d\u0430") < 0);
    assert(phone_name_order("\u0410\u043d\u043d\u0430", "\u0411\u043e") < 0);
    char part[PHONE_NAME];
    assert((phone_matched("68", "Mum", part), !strcmp(part, "Mu")) && (phone_matched("66", "Alex Morgan", part), !strcmp(part, "Mo")));
    assert((phone_matched("627", "O'Brien", part), !strcmp(part, "O'Br")) && (phone_matched("35", "\u00c9lise", part), !strcmp(part, "\u00c9l")));
    assert((phone_matched("077", "Alex", part), !strcmp(part, "077")) && (phone_matched("", "Alex", part), !*part));
    assert((phone_matched("55533", "Leeds", part), !strcmp(part, "Le")) && (phone_matched("533", "Leeds", part), !strcmp(part, "Lee")));
    // Away goes the last letter, however often it was pressed.
    char typed[PHONE_TYPED] = "55533333";
    static const char *const left[] = { "5553333", "55533", "555", "", "" };
    for (int i = 0; i < 5; ++i) assert((phone_unmatch(typed, "Leeds"), !strcmp(typed, left[i])));
    strcpy(typed, "533");
    phone_unmatch(typed, "Leeds");
    assert(!strcmp(typed, "53"));
    phone_unmatch(typed, "York");
    assert(!strcmp(typed, "5"));
    strcpy(typed, "253906");
    phone_unmatch(typed, "Alex Morgan");
    assert(!strcmp(typed, "25390"));

    static const struct { const char *in; bool british; const char *out; } spaced[] = {
        { "07700900142", true, "07700 900142" }, { "+447700900142", false, "+44 7700 900142" }, { "00447700900142", true, "+44 7700 900142" },
        { "02079460112", true, "020 7946 0112" }, { "01214960000", true, "0121 496 0000" }, { "01632960123", true, "01632 960123" },
        { "+441134960000", true, "+44 113 496 0000" }, { "08001111000", true, "0800 111 1000" }, { "+15551234567", false, "+1 555 123 4567" },
        { "01711234567", false, "01711234567" }, { "+491711234567", true, "+491711234567" }, { "0800 1111", true, "0800 1111" },
        { "020-79460112", true, "020 7946 0112" }, { "PayPal", true, "PayPal" }, { "112", true, "112" }, { "*100#", true, "*100#" }, { "", true, "" },
        { "1234567890123456789012345678901", true, "1234567890123456789012345678901" },
    };
    for (size_t i = 0; i < sizeof spaced / sizeof *spaced; ++i) {
        char out[PHONE_NUMBER];
        phone_spaced(spaced[i].in, spaced[i].british, out);
        assert(!strcmp(out, spaced[i].out) && (!*out || phone_same_number(out, spaced[i].in)));
    }

    char clean[PHONE_NUMBER];
    assert(phone_dialable("+44 (0)7700-900.123", clean) && !strcmp(clean, "+4407700900123"));
    assert(phone_dialable("*31#0800", clean) && phone_dialable("5", clean) && !strcmp(clean, "5"));
    assert(!phone_dialable("", clean) && !phone_dialable("+", clean) && !phone_dialable(" - ", clean));
    assert(!phone_dialable("*100#", clean) && !phone_dialable("PayPal", clean) && !phone_dialable("1+2", clean));
    assert(phone_dialable("1234567890123456789012345678901", clean));
    assert(!phone_dialable("12345678901234567890123456789012", clean));
    puts("OPENFLIP_PHONE_MATCH_OK");
    return 0;
}
