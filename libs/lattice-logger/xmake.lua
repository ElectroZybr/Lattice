target("lattice-logger")
    set_kind("shared")
    set_version("2.0.0", {soname = true})
    set_symbols("hidden")
    add_defines("LOGGER_BUILDING_LIBRARY")
    add_files("lattice-logger/**.cpp")
    add_headerfiles("(lattice-logger/**.hpp)")
    add_includedirs(".", {public = true})
    add_deps("lattice-tools", "lattice-messages", {public = true})
    add_rpathdirs("@loader_path")
    if is_plat("linux") then
        add_syslinks("pthread", {public = true})
    end

-- Tests of the library without the runtime: xmake run lattice-logger.tests
if has_config("lattice_build_extras") then
    target("lattice-logger.tests")
        set_kind("binary")
        add_files("tests/*_tests.cpp")
        add_deps("lattice-logger", "lattice-test-main")
end
