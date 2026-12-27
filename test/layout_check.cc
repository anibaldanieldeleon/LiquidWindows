// Checks where glass and screen reads go, at every display scale. No window and no screen needed.
#include "../src/layout.h"

#include <cstdio>
#include <cstdlib>

using namespace lw;

static int failures = 0;
#define CHECK(ok) do { if (!(ok)) { ++failures; printf("FAIL line %d: %s\n", __LINE__, #ok); } } while (0)

int main() {
    const RECT client{ -1300, 77, -1300 + 1001, 77 + 703 };
    for (float scale : { 1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.25f, 3.0f }) {
        const RECT whole = PieceOn(client, scale, 0, 0, 0, 0);
        CHECK(EqualRect(&whole, &client));
        for (int i = 0; i < 2000; ++i) {
            const float x = rand() % 300 + rand() % 4 / 4.0f, y = rand() % 200 * 1.0f, w = 1 + rand() % 200 + rand() % 4 / 4.0f, h = 1 + rand() % 90 * 1.0f;
            const RECT a = PieceOn(client, scale, x, y, w, h), right = PieceOn(client, scale, x + w, y, 50, h);
            CHECK(a.right == right.left);  // neighbours touch
            CHECK(std::abs(a.left - client.left - x * scale) <= 0.501f && std::abs(a.right - client.left - (x + w) * scale) <= 0.501f);
            CHECK(std::abs(a.top - client.top - y * scale) <= 0.501f && std::abs(a.bottom - client.top - (y + h) * scale) <= 0.501f);
        }
    }
    // Tiles cover everything, stay inside, and share one size no larger than allowed.
    for (int i = 0; i < 500; ++i) {
        const SIZE most{ 200 + rand() % 400, 150 + rand() % 300 };
        const RECT area{ -500, -300, -500 + 1 + rand() % 1500, -300 + 1 + rand() % 1000 };
        const auto tiles = Tiles(area, most);
        std::vector<char> seen((area.right - area.left) * (area.bottom - area.top));
        for (const RECT& t : tiles) {
            CHECK(t.left >= area.left && t.top >= area.top && t.right <= area.right && t.bottom <= area.bottom);
            CHECK(t.right - t.left == tiles[0].right - tiles[0].left && t.bottom - t.top == tiles[0].bottom - tiles[0].top);
            CHECK(t.right - t.left <= most.cx && t.bottom - t.top <= most.cy);
            for (LONG y = t.top; y < t.bottom; ++y) for (LONG x = t.left; x < t.right; ++x) seen[(y - area.top) * (area.right - area.left) + x - area.left] = 1;
        }
        CHECK(std::all_of(seen.begin(), seen.end(), [](char c) { return c != 0; }));
    }
    const RECT empty{};
    CHECK(Tiles(empty, { 100, 100 }).empty());
    // Small glass on a 1920 x 1080 main screen is one read; glass over a 3840 x 2160 one is read whole.
    const SIZE most{ 1920, 1080 };
    const RECT small{ 2500, 500, 3100, 900 }, wide{ 1920, 0, 5760, 2160 };
    RECT around = small;
    InflateRect(&around, 1500, 1500);
    const RECT one = WorthReading(around, small, most);
    CHECK(Tiles(one, most).size() == 1 && one.left <= small.left && one.right >= small.right);
    const RECT all = WorthReading(wide, wide, most);
    CHECK(EqualRect(&all, &wide) && Tiles(all, most).size() == 4);
    puts(failures ? "FAILED" : "PASS layout");
    return failures;
}
