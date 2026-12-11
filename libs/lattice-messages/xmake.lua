target("lattice-messages")
    set_kind("shared")
    set_version("2.0.0", {soname = true})
    set_symbols("hidden")
    add_defines("MESSAGES_BUILDING_LIBRARY")
    add_files("lattice-messages/**.cpp")
    add_headerfiles("(lattice-messages/**.hpp)")
    add_includedirs(".", {public = true})
    add_deps("lattice-tools", {public = true})
    if is_plat("linux") then
        add_syslinks("pthread", {public = true})
    end

-- Tests of the library without the runtime: xmake run lattice-messages.tests
if has_config("lattice_build_extras") then
    target("lattice-messages.tests")
        set_kind("binary")
        add_files("tests/*_tests.cpp")
        add_deps("lattice-messages", "lattice-test-main")
end
