#ifndef OPTICS_WAYLAND_TEST_POINTER_H
#define OPTICS_WAYLAND_TEST_POINTER_H

[[nodiscard]] bool test_pointer_open(void);
[[nodiscard]] bool test_pointer_move(void);
[[nodiscard]] bool test_pointer_scroll_and_click(void);
void test_pointer_close(void);

#endif
