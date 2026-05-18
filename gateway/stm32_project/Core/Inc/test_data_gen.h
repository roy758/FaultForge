#ifndef TEST_DATA_GEN_H
#define TEST_DATA_GEN_H

typedef enum { TEST_MODE_HELLO = 0, TEST_MODE_SINE } test_mode_t;

void test_data_gen_init(void);
void test_data_gen_create_task(void);
void test_data_gen_set_mode(test_mode_t mode);

#endif /* TEST_DATA_GEN_H */
