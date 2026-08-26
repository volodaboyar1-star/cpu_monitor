load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")

cc_library(
    name = "cpu_monitor_lib",
    srcs = [
        "src/app.cpp",
        "src/cpu_monitor.cpp",
    ],
    hdrs = [
        "src/app.h",
        "src/cpu_monitor.h",
        "src/file_descriptor.h",
    ],
    copts = [
        "-std=c++17",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
    ],
    linkopts = ["-lpthread"],
    visibility = ["//visibility:public"],
)

cc_binary(
    name = "cpu_load_monitor",
    srcs = ["src/main.cpp"],
    copts = [
        "-std=c++17",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
    ],
    deps = [":cpu_monitor_lib"],
)

cc_test(
    name = "cpu_monitor_test",
    srcs = ["test/cpu_monitor_test.cpp"],
    copts = [
        "-std=c++17",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
    ],
    deps = [":cpu_monitor_lib"],
)
