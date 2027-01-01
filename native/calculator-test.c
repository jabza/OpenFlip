// The answer is only on the screen, so this looks inside.
#include "test.h"
#define calculator_app tested_app
#include "tools/calculator.c"
#include <math.h>

// Types it on the keypad. < is the Back key.
static const char *comes_to(const char *typed)
{
    static char text[20];
    key(HS_RIGHT_SOFT, 0);
    for (; *typed; ++typed)
        key(*typed == '+' ? HS_UP : *typed == '-' ? HS_DOWN : *typed == '*' ? HS_RIGHT : *typed == '/' ? HS_LEFT :
            *typed == '.' ? HS_STAR : *typed == '%' ? HS_HASH : *typed == '=' ? HS_OK : *typed == '<' ? HS_BACK :
            HS_DIGIT_0 + *typed - '0', 0);
    number_text(answer(), text);
    return wrong ? wrong : text;
}

static double value(struct number v) { return (double)v.digits / pow(10, v.places); }
static bool close_to(struct number v, double want) { return fabs(value(v) - want) <= 1e-13 * fabs(want) + 1e-15; }

void calculator_test(void)
{
    static const struct { const char *typed, *shown; } sums[] = {
        { "0.1+0.2=", "0.3" }, { "10-9.9=", "0.1" }, { "1000000.1-1000000=", "0.1" }, { "4.35*100=", "435" },
        { "1+2*3=", "7" }, { "2*3+4*5-6/2=", "23" }, { "12+", "12" }, { "12+3", "15" },
        { "2/3=", "0.666666666667" }, { "-2/3=", "-0.666666666667" }, { "1/3*3=", "1" }, { "1/3=*3=", "1" }, { "100/7*7=", "100" },
        { "5/0=", "Can't divide by 0" }, { "5/0.5=", "10" }, { "0/5=", "0" }, { "5/0=+=", "Can't divide by 0" }, { "5/0=8", "8" },
        // Twelve digits are typed and shown.
        { "1234567890123", "123456789012" }, { "999999*999999=", "999998000001" }, { "999999999999+0.1=", "999999999999" },
        { "999999999999+1=", "Too large" }, { "999999999999*999999999999=", "Too large" }, { "1/0.00000000001*100=", "Too large" },
        { "0.000001*0.000001=", "0.000000000001" }, { "0.00000000001*0.00000000001=", "0" }, { "999999999999+0.4*2=", "Too large" },
        // Once more with each =.
        { "5+3===", "14" }, { "2+3*4==", "56" }, { "5==", "5" }, { "80+10%==", "96.8" },
        { "7=+1=", "8" }, { "7=1=", "1" }, { "1/4=+<5=", "0.255" }, { "12+3=<4=", "16" }, { "3-5=*2=", "-4" },
        // A percentage of what it is added to, or of one.
        { "80+15%=", "92" }, { "80-15%=", "68" }, { "80*15%=", "12" }, { "15%=", "0.15" }, { "200+10%*2=", "200.2" },
        // What doesn't make a number is left out.
        { "+5", "5" }, { "-5+3=", "-2" }, { "5+-3=", "2" }, { "5+=", "5" }, { "-=", "0" }, { "-+5", "5" }, { "", "0" },
        { "0005", "5" }, { "0.50", "0.5" }, { "1..5", "1.5" }, { ".5", "0.5" }, { "5.+1=", "6" }, { "5%%3+1=", "1.05" }, { "%5", "5" },
    };
    for (size_t i = 0; i < sizeof sums / sizeof *sums; ++i) {
        const char *shown = comes_to(sums[i].typed);
        if (strcmp(shown, sums[i].shown)) fprintf(stderr, "%s shows %s\n", sums[i].typed, shown);
        CHECK(!strcmp(shown, sums[i].shown));
    }
    unsigned random = 2027;
    for (int i = 0; i < 3000; ++i) {
        struct number v[2];
        for (int k = 0; k < 2; ++k) {
            random = random * 1103515245 + 12345;
            v[k] = (struct number){ (int64_t)(random >> 4) * (k ? 99991 : 1) % ten(i % 12 + 1) + 1, random >> 28 & 7 };
        }
        wrong = NULL;
        double a = value(v[0]), b = value(v[1]);
        struct number sum = add(v[0], v[1]), product = multiply(v[0], v[1]), ratio = divide(v[0], v[1]);
        if (!wrong) CHECK(close_to(sum, a + b) && close_to(product, a * b) && close_to(ratio, a / b));
    }

    // The line ends at forty. The start of it goes, and the rest still counts.
    char typed[100] = "";
    for (int i = 0; i < 30; ++i) strcat(typed, "1+");
    CHECK(!strcmp(comes_to(typed), "20") && strlen(line) == LINE && key(HS_DIGIT_1, 0) == APP_IGNORED);
    struct phone s = { .page = HOME };
    CHECK(os_open(&s, tool_find("calculator"), 0));
    press(&s, "12*5u3r4", 0);
    frame(&s, "calculator", 0);
    press(&s, "o5l0o", 0);
    frame(&s, "calculator-zero", 0);
    // The line stays for the next visit. Back takes away one sign at a time, then leaves.
    press(&s, "<", 0);
    CHECK(os_open(&s, tool_find("calculator"), 0));
    press(&s, "bbb", 0);
    CHECK(s.page == APP);
    press(&s, "b", 0);
    CHECK(s.page == HOME);
}
