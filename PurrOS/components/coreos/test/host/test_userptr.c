/* purr_userptr: the pointer-range rule every catcall will use. */
#include <string.h>
#include "testkit.h"
#include "purr_userptr.h"

int main(void)
{
    static char image[100], stack[50], ro[20], other[10];
    purr_up_set_t s;
    purr_up_init(&s);
    CHECK_EQ(purr_up_add(&s, image, sizeof image, PURR_UP_R | PURR_UP_W), 0);
    CHECK_EQ(purr_up_add(&s, stack, sizeof stack, PURR_UP_R | PURR_UP_W), 0);
    CHECK_EQ(purr_up_add(&s, ro, sizeof ro, PURR_UP_R), 0);
    CHECK(purr_up_ok(&s, image, 100, PURR_UP_W));
    CHECK(purr_up_ok(&s, image + 99, 1, PURR_UP_R));
    CHECK(!purr_up_ok(&s, image + 99, 2, PURR_UP_R));                 /* one byte over the end */
    CHECK(!purr_up_ok(&s, image - 1, 2, PURR_UP_R));                  /* one byte before the start */
    CHECK(purr_up_ok(&s, ro, 20, PURR_UP_R));
    CHECK(!purr_up_ok(&s, ro, 1, PURR_UP_W));                         /* read-only grant */
    CHECK(!purr_up_ok(&s, other, 1, PURR_UP_R));                      /* not in the set at all */
    CHECK(!purr_up_ok(&s, NULL, 0, PURR_UP_R));
    CHECK(purr_up_ok(&s, image, 0, PURR_UP_R));                       /* empty is fine */
    CHECK(!purr_up_ok(&s, image, (size_t)-1, PURR_UP_R));             /* wrap-around */
    CHECK(!purr_up_ok(&s, (void *)(uintptr_t)-8, 16, PURR_UP_R));
    CHECK(!purr_up_ok(NULL, image, 1, PURR_UP_R));
    /* strings */
    strcpy(image, "hello");
    CHECK(purr_up_str_ok(&s, image, 100));
    CHECK(!purr_up_str_ok(&s, image, 5));                             /* NUL is the 6th byte */
    CHECK(purr_up_str_ok(&s, image, 6));
    memset(stack, 'a', sizeof stack);                                 /* no NUL inside the range */
    CHECK(!purr_up_str_ok(&s, stack, 1000));
    stack[49] = 0;
    CHECK(purr_up_str_ok(&s, stack, 1000));
    CHECK(!purr_up_str_ok(&s, other, 10));
    CHECK(!purr_up_str_ok(&s, NULL, 10));
    CHECK(!purr_up_str_ok(&s, image, 0));
    /* grants */
    CHECK_EQ(purr_up_add(&s, other, sizeof other, PURR_UP_R), 0);
    CHECK(purr_up_ok(&s, other, 10, PURR_UP_R));
    CHECK_EQ(purr_up_remove(&s, other), 0);
    CHECK(!purr_up_ok(&s, other, 1, PURR_UP_R));
    CHECK_EQ(purr_up_remove(&s, other), -1);
    CHECK(purr_up_ok(&s, image, 100, PURR_UP_W));                     /* the others survive a removal */
    CHECK_EQ(purr_up_add(&s, NULL, 4, PURR_UP_R), -1);
    CHECK_EQ(purr_up_add(&s, other, 0, PURR_UP_R), -1);
    CHECK_EQ(purr_up_add(&s, other, 4, 0), -1);
    CHECK_EQ(purr_up_add(&s, (void *)(uintptr_t)-8, 16, PURR_UP_R), -1);
    for (int i = 0; i < PURR_UP_MAX; i++) purr_up_add(&s, other + i % 3, 1, PURR_UP_R);
    CHECK_EQ(purr_up_add(&s, other, 1, PURR_UP_R), -1);               /* full */
    TK_DONE("userptr");
}
