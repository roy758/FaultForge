#ifndef TEST_DATA_GEN_H
#define TEST_DATA_GEN_H

typedef enum {
    TEST_MODE_HELLO = 0,   /* 固定字符串，每 500ms 一次 */
    TEST_MODE_SINE,        /* 正弦波，每 200ms 一次      */
} test_mode_t;

void test_data_gen_init(void);
void test_data_gen_set_mode(test_mode_t mode);
void test_data_gen_create_task(void);

#endif /* TEST_DATA_GEN_H */
