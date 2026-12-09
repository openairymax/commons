// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_service_discovery_discover.c
 * @brief 服务发现 discover 域单元测试（discover/discover_by_type/discover_by_tags/依赖查询）
 */

#include "test_service_discovery_internal.h"
#include "service_discovery.h"
/* O-74：直接观察 sd_create 选中的后端，验证默认选择而非仅测文件后端本身。 */
#include "service_discovery_internal.h"
#include "safe_string_utils.h"
#include "airy_memory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif

/* ==================== 13. sd_discover - discover registered instances ==================== */
void test_sd_discover_normal(void)
{
    TEST("sd_discover - discover registered instances");
    service_discovery_t sd = sd_create(NULL);
    ASSERT(sd != NULL, "create");

    sd_instance_t inst1 = make_instance("inst-001", "tcp://127.0.0.1:8080");
    sd_instance_t inst2 = make_instance("inst-002", "tcp://127.0.0.1:8081");

    sd_register(sd, "api-gateway", "gateway", &inst1, "", "");
    sd_register(sd, "api-gateway", "gateway", &inst2, "", "");

    sd_instance_t instances[8];
    uint32_t found = 0;
    int ret = sd_discover(sd, "api-gateway", instances, 8, &found);
    ASSERT(ret == 0, "discover should succeed");
    ASSERT(found == 2, "should find 2 instances");

    sd_destroy(sd);
    PASS();
}

/* ==================== 14. sd_discover - nonexistent service ==================== */
void test_sd_discover_nonexistent(void)
{
    TEST("sd_discover - nonexistent service");
    service_discovery_t sd = sd_create(NULL);
    ASSERT(sd != NULL, "create");

    sd_instance_t instances[8];
    uint32_t found = 99;
    int ret = sd_discover(sd, "nonexistent", instances, 8, &found);
    ASSERT(ret != 0, "discover nonexistent should return error");
    ASSERT(found == 0, "found count should be 0 for nonexistent");

    sd_destroy(sd);
    PASS();
}

/* ==================== 15. sd_discover_by_type ==================== */
void test_sd_discover_by_type(void)
{
    TEST("sd_discover_by_type - find services by type");
    service_discovery_t sd = sd_create(NULL);
    ASSERT(sd != NULL, "create");

    sd_instance_t inst1 = make_instance("inst-001", "tcp://127.0.0.1:8080");
    sd_instance_t inst2 = make_instance("inst-002", "tcp://127.0.0.1:9090");

    sd_register(sd, "auth-svc-1", "auth", &inst1, "", "");
    sd_register(sd, "auth-svc-2", "auth", &inst2, "", "");
    sd_register(sd, "web-svc-1", "web", &inst1, "", "");

    sd_service_entry_t entries[8];
    uint32_t found = 0;
    int ret = sd_discover_by_type(sd, "auth", entries, 8, &found);
    ASSERT(ret == 0, "discover_by_type should succeed");
    ASSERT(found == 2, "should find 2 auth services");

    ret = sd_discover_by_type(sd, "web", entries, 8, &found);
    ASSERT(ret == 0, "discover_by_type web should succeed");
    ASSERT(found == 1, "should find 1 web service");

    ret = sd_discover_by_type(sd, "nonexistent", entries, 8, &found);
    ASSERT(ret == 0, "discover_by_type nonexistent should succeed with 0");
    ASSERT(found == 0, "should find 0 for unknown type");

    sd_destroy(sd);
    PASS();
}

/* ==================== 16. sd_discover_by_tags ==================== */
void test_sd_discover_by_tags(void)
{
    TEST("sd_discover_by_tags - find services by tags");
    service_discovery_t sd = sd_create(NULL);
    ASSERT(sd != NULL, "create");

    sd_instance_t inst = make_instance("inst-001", "tcp://127.0.0.1:8080");

    sd_register(sd, "svc-a", "typeA", &inst, "critical,frontend", "");
    sd_register(sd, "svc-b", "typeB", &inst, "critical,backend", "");
    sd_register(sd, "svc-c", "typeC", &inst, "optional,frontend", "");

    sd_service_entry_t entries[8];
    uint32_t found = 0;
    int ret = sd_discover_by_tags(sd, "critical", entries, 8, &found);
    ASSERT(ret == 0, "discover_by_tags should succeed");
    ASSERT(found == 2, "should find 2 critical services");

    ret = sd_discover_by_tags(sd, "frontend", entries, 8, &found);
    ASSERT(ret == 0, "discover_by_tags frontend should succeed");
    ASSERT(found == 2, "should find 2 frontend services");

    ret = sd_discover_by_tags(sd, "backend", entries, 8, &found);
    ASSERT(ret == 0, "discover_by_tags backend should succeed");
    ASSERT(found == 1, "should find 1 backend service");

    sd_destroy(sd);
    PASS();
}

/* ==================== 24. sd_get_dependencies ==================== */
void test_sd_get_dependencies(void)
{
    TEST("sd_get_dependencies - retrieve dependencies");
    service_discovery_t sd = sd_create(NULL);
    ASSERT(sd != NULL, "create");

    sd_instance_t inst = make_instance("inst-001", "tcp://127.0.0.1:8080");
    sd_register(sd, "dep-svc", "test", &inst, "", "db-service,log-service,cache");

    char deps[SD_MAX_DEPS_LEN];
    AIRY_MEMSET(deps, 0, sizeof(deps));
    int ret = sd_get_dependencies(sd, "dep-svc", deps, sizeof(deps));
    ASSERT(ret == 0, "get_dependencies should succeed");
    ASSERT(strstr(deps, "db-service") != NULL, "should contain db-service");
    ASSERT(strstr(deps, "log-service") != NULL, "should contain log-service");
    ASSERT(strstr(deps, "cache") != NULL, "should contain cache");

    ret = sd_get_dependencies(sd, "nonexistent", deps, sizeof(deps));
    ASSERT(ret != 0, "get_dependencies on nonexistent should fail");

    sd_destroy(sd);
    PASS();
}

/* ==================== 25. sd_check_dependencies ==================== */
void test_sd_check_dependencies(void)
{
    TEST("sd_check_dependencies - check dependency health");
    service_discovery_t sd = sd_create(NULL);
    ASSERT(sd != NULL, "create");

    sd_instance_t inst = make_instance("inst-001", "tcp://127.0.0.1:8080");
    sd_register(sd, "app-svc", "app", &inst, "", "db-service,cache-service");

    sd_instance_t db_inst = make_instance("db-001", "tcp://127.0.0.1:5432");
    sd_register(sd, "db-service", "db", &db_inst, "", "");

    char missing[SD_MAX_DEPS_LEN];
    AIRY_MEMSET(missing, 0, sizeof(missing));
    int ret = sd_check_dependencies(sd, "app-svc", missing, sizeof(missing));
    ASSERT(ret != 0, "check_deps should indicate missing deps");

    ret = sd_check_dependencies(sd, "app-svc", NULL, 0);
    ASSERT(ret != 0, "check_deps with NULL buffer should still report missing");

    sd_instance_t cache_inst = make_instance("cache-001", "tcp://127.0.0.1:6379");
    sd_register(sd, "cache-service", "cache", &cache_inst, "", "");

    AIRY_MEMSET(missing, 0, sizeof(missing));
    ret = sd_check_dependencies(sd, "app-svc", missing, sizeof(missing));
    ASSERT(ret == 0, "check_deps should succeed when all deps are present");

    sd_destroy(sd);
    PASS();
}

/* ==================== 35. sd_discover with max_count limit ==================== */
void test_sd_discover_max_count(void)
{
    TEST("sd_discover - max_count limit");
    service_discovery_t sd = sd_create(NULL);
    ASSERT(sd != NULL, "create");

    sd_instance_t inst1 = make_instance("inst-001", "tcp://127.0.0.1:8080");
    sd_instance_t inst2 = make_instance("inst-002", "tcp://127.0.0.1:8081");
    sd_instance_t inst3 = make_instance("inst-003", "tcp://127.0.0.1:8082");

    sd_register(sd, "limit-svc", "test", &inst1, "", "");
    sd_register(sd, "limit-svc", "test", &inst2, "", "");
    sd_register(sd, "limit-svc", "test", &inst3, "", "");

    sd_instance_t instances[2];
    uint32_t found = 0;
    int ret = sd_discover(sd, "limit-svc", instances, 2, &found);
    ASSERT(ret == 0, "discover should succeed");
    ASSERT(found == 2, "should return at most 2 instances");

    sd_destroy(sd);
    PASS();
}

/* ==================== 38. sd_discover returns only healthy ==================== */
void test_sd_discover_only_healthy(void)
{
    TEST("sd_discover - returns only healthy instances");
    service_discovery_t sd = sd_create(NULL);
    ASSERT(sd != NULL, "create");

    sd_instance_t inst_healthy = make_instance("inst-h", "tcp://127.0.0.1:8080");
    inst_healthy.healthy = true;

    sd_instance_t inst_unhealthy = make_instance("inst-u", "tcp://127.0.0.1:8081");
    inst_unhealthy.healthy = false;

    sd_register(sd, "mixed-svc", "test", &inst_healthy, "", "");
    sd_register(sd, "mixed-svc", "test", &inst_unhealthy, "", "");

    sd_instance_t instances[8];
    uint32_t found = 0;
    int ret = sd_discover(sd, "mixed-svc", instances, 8, &found);
    ASSERT(ret == 0, "discover should succeed");
    ASSERT(found == 1, "should return only healthy instances");
    ASSERT(strcmp(instances[0].instance_id, "inst-h") == 0,
           "returned instance should be the healthy one");

    sd_destroy(sd);
    PASS();
}

/* ==================== 39. O-74 默认后端选择 ==================== */
void test_sd_backend_runtime_default(void)
{
    TEST("sd backend - runtime dir selects file backend");
#if defined(_WIN32) || !defined(AIRY_HAS_CJSON)
    PASS();
#else
    char tmpl[] = "/tmp/airy_sd_rt_XXXXXX";
    char *dir = mkdtemp(tmpl);
    ASSERT(dir != NULL, "mkdtemp");
    setenv("AIRY_RUNTIME_DIR", dir, 1);
    unsetenv("AIRY_SD_BACKEND");
    service_discovery_t sd = sd_create(NULL);
    ASSERT(sd != NULL, "create with runtime dir");
    const sd_backend_t *b = ((const sd_internal_t *)sd)->backend;
    ASSERT(b != NULL && strcmp(b->name, "file") == 0,
           "runtime dir must select cross-process file backend");
    sd_instance_t inst = make_instance("fx-001", "tcp://127.0.0.1:18080");
    ASSERT(sd_register(sd, "fx-svc", "fx", &inst, "", "") == 0, "register on file backend");
    char path[600];
    snprintf(path, sizeof(path), "%s/sd/fx-svc.json", dir);
    FILE *fp = fopen(path, "r");
    ASSERT(fp != NULL, "file backend must persist registry to $AIRY_RUNTIME_DIR/sd");
    char body[512];
    size_t n = fp ? fread(body, 1, sizeof(body) - 1, fp) : 0;
    if (fp)
        fclose(fp);
    body[n] = '\0';
    ASSERT(strstr(body, "fx-svc") != NULL, "persisted registry must contain service name");
    sd_destroy(sd);

    /* O-74：无运行时域也不再回落到进程内 shm——sd_backend_select 仍返回
     * 文件后端（其目录回落 $AIRY_HOME/state/sd，同机跨进程可见）。 */
    unsetenv("AIRY_RUNTIME_DIR");
    const sd_backend_t *b2 = sd_backend_select();
    ASSERT(b2 != NULL && strcmp(b2->name, "file") == 0,
           "no runtime dir still selects cross-process file backend");

    /* shm 仅在显式选择时启用（单进程嵌入/测试）。 */
    setenv("AIRY_SD_BACKEND", "shm", 1);
    const sd_backend_t *b3 = sd_backend_select();
    ASSERT(b3 != NULL && strcmp(b3->name, "shm") == 0,
           "explicit AIRY_SD_BACKEND=shm must select process-local backend");

    remove(path);
    char sd_dir[600];
    snprintf(sd_dir, sizeof(sd_dir), "%s/sd", dir);
    rmdir(sd_dir);
    rmdir(dir);
    PASS();
#endif
}
