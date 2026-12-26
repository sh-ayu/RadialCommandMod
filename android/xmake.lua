add_rules("mode.debug", "mode.release")
set_policy("package.requires_lock", true)

if is_plat("android") then
    -- Same preloader package definition as the other Android ports, so the cached build is reused.
    package("preloader")
        set_homepage("https://github.com/LiteLDev/preloader-android")
        set_description("Preloader Android")
        add_urls("https://github.com/LiteLDev/preloader-android.git")
        add_versions("main", "main")
        add_deps("cmake")
        on_install("android", function (package)
            import("package.tools.cmake").install(package)
        end)
    package_end()

    add_requires("preloader", "fmt", "nlohmann_json")
    target("RadialCommandMod")
        set_kind("shared")
        set_languages("c++20")
        set_runtimes("c++_shared")
        add_files("src/*.cpp", "../src/core/*.cpp")
        add_includedirs("src", "../src")
        add_packages("preloader", "fmt", "nlohmann_json")
        add_links("log", "dl", "android")
        add_cxxflags("-Wall", "-Wextra", "-fexceptions")
        add_shflags("-Wl,-z,max-page-size=16384", "-Wl,--no-undefined")
        add_shflags("-Wl,-z,nodelete", {force = true})
        after_build(function(target)
            os.vrunv("python", {"scripts/package.py", target:targetfile(), get_config("ndk")})
        end)
else
    -- Host tests of everything that needs neither the game nor the launcher.
    add_requires("nlohmann_json")
    target("AndroidLogicTests")
        set_kind("binary")
        set_default(true)
        set_languages("c++20")
        add_undefines("NDEBUG")
        add_packages("nlohmann_json")
        add_includedirs("src", "../src")
        add_files("tests/AndroidLogicTests.cpp", "src/WheelView.cpp", "src/SettingsMenu.cpp", "src/TouchSettings.cpp", "../src/core/*.cpp")
        add_tests("default")
        if is_plat("windows") then
            add_cxflags("/W4", "/utf-8")
            add_defines("NOMINMAX", "UNICODE", "_CRT_SECURE_NO_WARNINGS")
        end
end
