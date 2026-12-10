target("lattice-tools")
    set_kind("headeronly")
    add_includedirs(".", {public = true})
    add_headerfiles("(lattice-tools/*.hpp)")
    add_packages("glm", {public = true})

if has_config("lattice_build_extras") then
    target("lattice-tools.tests")
        set_kind("binary")
        add_files("tests/*_tests.cpp")
        add_deps("lattice-tools", "lattice-test-main")
end
