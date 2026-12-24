/* The second stage's text screen (purr_finish.c): progress, the messages, done and failed, on both layouts. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_finish.h"

typedef struct {
    int r;
    const char *msg;
    int polls;
} mock_t;

static int m_poll(void *c, char *msg, size_t cap)
{
    mock_t *m = c;
    m->polls++;
    if (m->msg != NULL) {
        snprintf(msg, cap, "%s", m->msg);
    }
    return m->r;
}

static purr_tui_cell_t front[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS], shown[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS];

static int has(const purr_finish_t *f, int small, const char *text)
{
    purr_tui_t t;
    purr_tui_init(&t, small ? 25 : 40, small ? 25 : 15, front, shown);
    purr_finish_draw(f, &t);
    size_t n = strlen(text);
    for (int y = 0; y < t.rows; y++) {
        for (int x = 0; x + (int)n <= t.cols; x++) {
            size_t i = 0;
            while (i < n && t.front[y * t.cols + x + (int)i].ch == (uint8_t)text[i]) {
                i++;
            }
            if (i == n) {
                return 1;
            }
        }
    }
    return 0;
}

static void test_progress(void)
{
    mock_t m = {-1, NULL, 0};
    purr_finish_t f;
    purr_finish_init(&f, &purr_bk_style_dos, m_poll, &m, 0);
    CHECK(has(&f, 0, "Just a few more minutes"));
    CHECK(has(&f, 0, "Your files are safe."));
    purr_finish_tick(&f, 10);                                     /* the first tick polls at once: not started yet, so no progress */
    CHECK_EQ(m.polls, 1);
    CHECK_EQ(f.pct, 0);
    CHECK_EQ(purr_finish_state(&f), PURR_FINISH_RUNNING);

    m.r = 460;
    m.msg = "Installing the modules...";
    purr_finish_tick(&f, 100);                                    /* too soon to poll again */
    CHECK_EQ(m.polls, 1);
    purr_finish_tick(&f, 200);
    CHECK_EQ(m.polls, 2);
    CHECK_EQ(f.pct, 46);
    CHECK(has(&f, 0, "Installing the modules..."));
    CHECK(has(&f, 0, " 46%"));
    CHECK(has(&f, 0, "Keep it charged or plugged in."));

    m.r = 1000;
    m.msg = "System installed";
    purr_finish_tick(&f, 300);
    CHECK_EQ(purr_finish_state(&f), PURR_FINISH_OK);
    CHECK_EQ(f.pct, 100);
    CHECK(has(&f, 0, "100%"));
    int polls = m.polls;
    purr_finish_tick(&f, 1000);                                   /* done: it stops polling */
    CHECK_EQ(m.polls, polls);
}

static void test_failed(void)
{
    mock_t m = {300, "Installing the kernel...", 0};
    purr_finish_t f;
    purr_finish_init(&f, &purr_bk_style_dos, m_poll, &m, 0);
    purr_finish_tick(&f, 300);
    CHECK_EQ(f.pct, 30);
    m.r = -2;
    m.msg = "No network, so the rest wasn't installed.";
    purr_finish_tick(&f, 300);
    CHECK_EQ(purr_finish_state(&f), PURR_FINISH_FAILED);
    CHECK(has(&f, 0, "The install did not finish."));
    CHECK_EQ(f.pct, 30);                                          /* the bar stays where it stopped */
    CHECK(!has(&f, 0, "Enter:"));
    f.hint = "Enter: choose Wi-Fi";
    CHECK(has(&f, 0, "Enter: choose Wi-Fi"));
}

static void test_small(void)
{
    mock_t m = {700, "Installing the modules...", 0};
    purr_finish_t f;
    purr_finish_init(&f, &purr_bk_style_phosphor, m_poll, &m, 1);
    purr_finish_tick(&f, 300);
    CHECK(has(&f, 1, "Almost there"));
    CHECK(has(&f, 1, " 70%"));
    CHECK(has(&f, 1, "Keep it charged."));

    purr_finish_init(&f, &purr_bk_style_dos, NULL, NULL, 0);      /* no poll call: the same as a failed install */
    purr_finish_tick(&f, 300);
    CHECK_EQ(purr_finish_state(&f), PURR_FINISH_FAILED);
}

int main(void)
{
    test_progress();
    test_failed();
    test_small();
    TK_DONE("test_finish");
}
