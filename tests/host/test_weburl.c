/* What is typed becomes an address (gui/weburl.c). */
#include <stdio.h>
#include <string.h>
#include "../../gui/weburl.h"
static int fails; static char o[256];
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %d: %s (%s)\n", __LINE__, #x, o); } } while (0)
static bool t(const char *in, const char *want) { o[0] = 0; return weburl_from_text(in, o, sizeof o) && !strcmp(o, want); }
#define S "https://duckduckgo.com/?q="
int main(void) {
    CHECK(t("https://a.org/x?y=1&z=%20#q", "https://a.org/x?y=1&z=%20#q") && t("HTTP://a", "HTTP://a"));
    CHECK(t("  https://a.org/a b\"c \n", "https://a.org/a%20b%22c"));
    CHECK(t("careos.org", "careos.org") && t("en.wikipedia.org/wiki/A_b?x=1", "en.wikipedia.org/wiki/A_b?x=1") && t("10.0.2.2:8080/x", "http://10.0.2.2:8080/x"));
    CHECK(t("localhost:3000", "http://localhost:3000") && t("localhost/x", "http://localhost/x") && t("m\xC3\xBCller.de", "m\xC3\xBCller.de"));
    CHECK(t("localhost", S "localhost") && t("cats", S "cats") && t("is a.b good?", S "is%20a.b%20good%3F"));
    CHECK(t("-profile", S "-profile") && t("--headless.x", S "--headless.x") && t("-a.org", S "-a.org"));      /* never an option */
    CHECK(t("a&b=c%d+e", S "a%26b%3Dc%25d%2Be") && t("\xC3\xA9t\xC3\xA9", S "%C3%A9t%C3%A9"));
    CHECK(t("the end.", S "the%20end.") && t("end.", S "end.") && t(".org", S ".org") && t("a..b", S "a..b") && t("a.b:x", S "a.b%3Ax"));
    CHECK(t("javascript:alert(1.5)", S "javascript%3Aalert%281.5%29") && t("file:///etc/passwd.x", S "file%3A%2F%2F%2Fetc%2Fpasswd.x") && t("me@a.org", S "me%40a.org"));
    CHECK(t("careos.org:8080/x", "http://careos.org:8080/x") && t("careos.org:443", "https://careos.org:443") && t("a.b/x:1", "a.b/x:1"));   /* else "careos.org" could pass for a scheme */
    CHECK(!t("", "") && !weburl_from_text("  \t ", o, sizeof o) && !weburl_from_text("https://", o, sizeof o));
    char big[400]; memset(big, 'x', 399); big[399] = 0;
    CHECK(!weburl_from_text(big, o, sizeof o));
    memcpy(big, "https://", 8); CHECK(!weburl_from_text(big, o, sizeof o));
    CHECK(weburl_from_text("abcd", o, sizeof S + 4) && !weburl_from_text("abcd", o, sizeof S + 3) && !weburl_from_text("abc\xC3", o, sizeof S + 5));
    CHECK(weburl_from_path("/home/me/my page #1?%.html", o, sizeof o) && !strcmp(o, "file:///careos/home/me/my%20page%20%231%3F%25.html"));
    CHECK(!weburl_from_path("x.html", o, sizeof o) && !weburl_from_path("", o, sizeof o) && !weburl_from_path("/home/me/a.html", o, 20));
    printf(fails ? "test_weburl: %d failed\n" : "test_weburl: ok\n", fails);
    return fails != 0;
}
