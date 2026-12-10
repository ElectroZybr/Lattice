#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

namespace Lattice {
namespace {

struct ContextItem {};
constexpr std::string_view itemRole = typeKey<ContextItem>();

// Sibling objects of one type become candidates of that type's role.
NodeId item(RuntimeFixture& fixture, NodeId parent, std::string_view name) {
    return fixture.build(parent).emplace<ContextItem>(name).id();
}

}

TEST(NodeContext_CreateRole, RuntimeFixture,
    "Повторный запрос одной роли должен возвращать тот же RoleId.")
{
    const RoleId a = fixture.run_ctx.nodes.context.role(itemRole);
    const RoleId b = fixture.run_ctx.nodes.context.role(itemRole);

    REQUIRE(a == b);
    REQUIRE(fixture.run_ctx.nodes.context.findRole(itemRole) == a);
}

TEST(NodeContext_CreateScope, RuntimeFixture,
    "Повторное создание scope для одной ноды должно возвращать тот же ContextScopeId.")
{
    const ContextScopeId a = fixture.run_ctx.nodes.context.createScope(fixture.root);
    const ContextScopeId b = fixture.run_ctx.nodes.context.createScope(fixture.root);

    REQUIRE(a == b);
    REQUIRE(fixture.run_ctx.nodes.context.findScope(fixture.root) == a);
}

TEST(NodeContext_RootScope, RuntimeFixture,
    "Scope корневой ноды должен становиться root scope.")
{
    const ContextScopeId scope = fixture.run_ctx.nodes.context.createScope(fixture.root);

    REQUIRE(fixture.run_ctx.nodes.context.root() == scope);
}

TEST(NodeContext_SetGet, RuntimeFixture,
    "set должен записывать target роли в scope.")
{
    const NodeId target = item(fixture, fixture.root, "1");

    const ContextScopeId scope = fixture.run_ctx.nodes.context.createScope(fixture.root);
    const RoleId role = fixture.run_ctx.nodes.context.role(itemRole);

    fixture.run_ctx.nodes.context.addCandidate(scope, role, target);
    fixture.run_ctx.nodes.context.set(scope, role, target);

    REQUIRE(fixture.run_ctx.nodes.context.resolveInfo(scope, role).target == target);
}

TEST(NodeContext_SetUpdatesEntry, RuntimeFixture,
    "Повторный set одной роли должен заменять target, а не создавать вторую запись.")
{
    const NodeId a = item(fixture, fixture.root, "1");
    const NodeId b = item(fixture, fixture.root, "2");

    const ContextScopeId scope = fixture.run_ctx.nodes.context.findScope(fixture.root);
    const RoleId role = fixture.run_ctx.nodes.context.findRole(itemRole);

    fixture.run_ctx.nodes.context.set(scope, role, b);

    REQUIRE(fixture.run_ctx.nodes.context.resolveInfo(scope, role).target == b);
    REQUIRE(std::ranges::count(fixture.run_ctx.nodes.context.scope(scope)->roles, role, &ContextEntry::role) == 1);
}

TEST(NodeContext_ResolveLocal, RuntimeFixture,
    "Несколько локальных кандидатов без выбора должны быть неоднозначны.")
{
    const NodeId branch = fixture.run_ctx.nodes.factory.folder(fixture.root, "branch");
    item(fixture, branch, "1");
    item(fixture, branch, "2");

    const ContextScopeId scope = fixture.run_ctx.nodes.context.findScope(branch);
    const RoleId role = fixture.run_ctx.nodes.context.findRole(itemRole);

    REQUIRE(fixture.run_ctx.nodes.context.resolveInfo(scope, role).state == ContextResolutionState::Ambiguous);
}

TEST(NodeContext_ResolveInherited, RuntimeFixture,
    "Неоднозначность родительского scope должна наследоваться.")
{
    item(fixture, fixture.root, "1");
    item(fixture, fixture.root, "2");

    const NodeId branch = fixture.run_ctx.nodes.factory.folder(fixture.root, "branch");
    const ContextScopeId branchScope = fixture.run_ctx.nodes.context.createScope(branch);
    const RoleId role = fixture.run_ctx.nodes.context.findRole(itemRole);

    REQUIRE(fixture.run_ctx.nodes.context.resolveInfo(branchScope, role).state == ContextResolutionState::Ambiguous);
}

TEST(NodeContext_ResetRestoresInheritance, RuntimeFixture,
    "reset должен удалить локальный override и восстановить наследование.")
{
    const NodeId rootA = item(fixture, fixture.root, "1");
    item(fixture, fixture.root, "2");

    const RoleId role = fixture.run_ctx.nodes.context.findRole(itemRole);
    const ContextScopeId rootScope = fixture.run_ctx.nodes.context.findScope(fixture.root);
    fixture.run_ctx.nodes.context.set(rootScope, role, rootA);

    const NodeId branch = fixture.run_ctx.nodes.factory.folder(fixture.root, "branch");
    const NodeId branchA = item(fixture, branch, "1");
    item(fixture, branch, "2");

    const ContextScopeId scope = fixture.run_ctx.nodes.context.findScope(branch);
    fixture.run_ctx.nodes.context.set(scope, role, branchA);

    fixture.run_ctx.nodes.context.reset(scope, role);

    REQUIRE(fixture.run_ctx.nodes.context.resolve(scope, role) == rootA);
}

TEST(NodeContext_LocalScopeInheritsParentAmbiguity, RuntimeFixture,
    "Пустой локальный scope должен наследовать неоднозначность родителя.")
{
    item(fixture, fixture.root, "1");
    item(fixture, fixture.root, "2");

    const NodeId branch = fixture.run_ctx.nodes.factory.folder(fixture.root, "branch");
    const ContextScopeId scope = fixture.run_ctx.nodes.context.createScope(branch);
    const RoleId role = fixture.run_ctx.nodes.context.findRole(itemRole);

    REQUIRE(fixture.run_ctx.nodes.context.resolveInfo(scope, role).state == ContextResolutionState::Ambiguous);
}

TEST(NodeContext_ParentScope, RuntimeFixture,
    "parentScope должен пропускать ноды без scope и находить ближайший родительский scope.")
{
    item(fixture, fixture.root, "1");
    item(fixture, fixture.root, "2");

    const NodeId folder = fixture.run_ctx.nodes.factory.folder(fixture.root, "folder");
    const NodeId branch = fixture.run_ctx.nodes.factory.folder(folder, "branch");

    const ContextScopeId rootScope = fixture.run_ctx.nodes.context.findScope(fixture.root);
    const ContextScopeId branchScope = fixture.run_ctx.nodes.context.createScope(branch);

    REQUIRE(fixture.run_ctx.nodes.context.parentScope(branchScope) == rootScope);
}

TEST(NodeContext_GlobalResolveRoot, RuntimeFixture,
    "Глобальный resolve должен сообщать неоднозначность root scope.")
{
    item(fixture, fixture.root, "1");
    item(fixture, fixture.root, "2");

    const RoleId role = fixture.run_ctx.nodes.context.findRole(itemRole);

    REQUIRE(fixture.run_ctx.nodes.context.resolveInfo(role).state == ContextResolutionState::Ambiguous);
}

TEST(NodeContext_FactoryAccumulatesCandidates, RuntimeFixture,
    "Создание одинаковых компонентов должно сохранять полный набор кандидатов.")
{
    item(fixture, fixture.root, "1");
    item(fixture, fixture.root, "2");

    const ContextScopeId scope = fixture.run_ctx.nodes.context.findScope(fixture.root);
    const RoleId role = fixture.run_ctx.nodes.context.findRole(itemRole);

    item(fixture, fixture.root, "3");

    const auto result = fixture.run_ctx.nodes.context.resolveInfo(scope, role);
    REQUIRE(result.state == ContextResolutionState::Ambiguous);
    REQUIRE(result.candidates.size() == 3);
}

}
