// Author: Xiaochao Zhou
// Daily allowance text and refresh behavior, tested without a GUI or the real saved file.
#include "doctest.h"

#include "BudgetController.h"
#include "BudgetModel.h"
#include "persistence_test_support.h"

using persistence_test::FakeDisplay;

namespace {
struct AllowanceScreen {
    QDate today{2026, 11, 21};
    int clockReads = 0;
    BudgetModel model;
    BudgetController controller{model, [this] {
                                    ++clockReads;
                                    return today;
                                }};
    FakeDisplay display;

    AllowanceScreen() { controller.setDisplay(&display); }

    void seedFood(const QString &amount = QStringLiteral("200"),
                  const QDate &start = QDate(2026, 11, 21),
                  const QDate &end = QDate(2026, 11, 25)) {
        REQUIRE(controller.createBudget(QStringLiteral("Food"), amount, start, end));
    }

    BudgetRow row(qsizetype index = 0) const {
        const BudgetScreen screen = controller.screen();
        REQUIRE(index >= 0);
        REQUIRE(index < screen.budgets.size());
        return screen.budgets.at(index);
    }
};
}

TEST_CASE("the controller displays remaining money divided by inclusive remaining days") {
    AllowanceScreen app;
    app.seedFood();

    const BudgetRow row = app.row();
    CHECK(row.dailyAllowance == QStringLiteral("$40.00/day"));
    CHECK(row.allowanceDetail.contains(QStringLiteral("$200.00")));
    CHECK(row.allowanceDetail.contains(QStringLiteral("5 days")));
    CHECK(app.display.screens.back().budgets.at(0).dailyAllowance == row.dailyAllowance);
}

TEST_CASE("saving an expense immediately pushes a recalculated daily allowance") {
    AllowanceScreen app;
    app.seedFood();

    REQUIRE(app.controller.addExpense(QStringLiteral("20"), app.today, QStringLiteral("Food")));

    CHECK(app.display.screens.back().budgets.at(0).dailyAllowance == QStringLiteral("$36.00/day"));
    CHECK(app.display.screens.back().remaining == QStringLiteral("$180.00"));
}

TEST_CASE("Budgets gives the through-today average while Home reserves future entries") {
    AllowanceScreen app;
    app.seedFood("100");
    REQUIRE(app.controller.addExpense("18.125", app.today, "Food"));
    REQUIRE(app.controller.addExpense("10", app.today.addDays(1), "Food"));

    const auto screen = app.controller.screen();
    REQUIRE(screen.budgets.size() == 1);
    CHECK(screen.budgets.front().dailyAllowance == "$16.375/day");
    CHECK(screen.budgets.front().allowanceDetail.contains("$81.875"));
    REQUIRE(screen.activeBudgets.size() == 1);
    CHECK(screen.activeBudgets.front().dailyAllowance == "$14.37/day");
    CHECK(screen.dailyAllowance == "$14.37/day");
}

TEST_CASE("editing a budget's category and end date updates its daily guidance") {
    AllowanceScreen app;
    app.seedFood("100");
    REQUIRE(app.controller.addExpense("20", app.today, "Food"));
    REQUIRE(app.controller.addExpense("5.005", app.today, "Transport"));
    REQUIRE(app.controller.updateBudget(0, "Transport", "30", app.today, app.today.addDays(1)));

    const auto &row = app.display.screens.back().budgets.front();
    CHECK(row.dailyAllowance == "$12.4975/day");
    CHECK(row.allowanceDetail.contains("$24.995"));
}

TEST_CASE("a budget amount update immediately changes its daily allowance") {
    AllowanceScreen app;
    app.seedFood();
    REQUIRE(app.controller.addExpense(QStringLiteral("20"), app.today, QStringLiteral("Food")));

    REQUIRE(app.controller.updateBudgetAmount(0, QStringLiteral("300")));

    CHECK(app.display.screens.back().budgets.at(0).dailyAllowance == QStringLiteral("$56.00/day"));
    CHECK(app.model.totalSpendingCents() == 2000);
}

TEST_CASE("confirming expense deletion restores that budget's daily allowance") {
    AllowanceScreen app;
    app.seedFood();
    REQUIRE(app.controller.addExpense(QStringLiteral("20"), app.today, QStringLiteral("Food")));
    REQUIRE(app.controller.requestDeleteExpense(0));

    REQUIRE(app.controller.resolveDelete(DeleteChoice::Delete));

    CHECK(app.display.screens.back().budgets.at(0).dailyAllowance == QStringLiteral("$40.00/day"));
    CHECK(app.model.expenses().isEmpty());
}

TEST_CASE("confirming budget deletion removes its allowance row") {
    AllowanceScreen app;
    app.seedFood();
    REQUIRE(app.controller.requestDeleteBudget(0));

    REQUIRE(app.controller.resolveDelete(DeleteChoice::Delete));

    CHECK(app.display.screens.back().budgets.isEmpty());
}

TEST_CASE("different budget periods receive separate category-specific daily allowances") {
    AllowanceScreen app;
    app.seedFood();
    REQUIRE(app.controller.createBudget(QStringLiteral("Transport"), QStringLiteral("50"),
                                        QDate(2026, 11, 1), QDate(2026, 11, 30)));
    REQUIRE(app.controller.addExpense(QStringLiteral("20"), app.today, QStringLiteral("Food")));

    const BudgetScreen screen = app.controller.screen();
    REQUIRE(screen.budgets.size() == 2);
    CHECK(screen.budgets.at(0).dailyAllowance == QStringLiteral("$36.00/day"));
    CHECK(screen.budgets.at(1).dailyAllowance == QStringLiteral("$5.00/day"));
}

TEST_CASE("a repeating daily division is visibly approximate and keeps its exact ratio") {
    AllowanceScreen app;
    app.seedFood(QStringLiteral("10"), app.today, QDate(2026, 11, 23));

    const BudgetRow row = app.row();
    CHECK(row.dailyAllowance == QStringLiteral("≈ $3.33/day"));
    CHECK(row.allowanceDetail.contains(QStringLiteral("$10.00 ÷ 3")));
    CHECK(app.model.totalCents() == 1000);
    CHECK(app.model.totalSpendingCents() == 0);
    CHECK(app.model.remainingBudgetCents() == 1000);
}

TEST_CASE("a shortened daily estimate never rounds up its displayed cents") {
    AllowanceScreen app;
    app.seedFood(QStringLiteral("20"), app.today, QDate(2026, 11, 23));

    CHECK(app.row().dailyAllowance == QStringLiteral("≈ $6.66/day"));
    CHECK(app.model.remainingBudgetCents() == 2000);
}

TEST_CASE("an exact daily fraction of a cent is displayed without rounding") {
    AllowanceScreen app;
    app.seedFood(QStringLiteral("0.01"), app.today, QDate(2026, 11, 22));
    REQUIRE(app.controller.addExpense(QStringLiteral("0.009"), app.today, QStringLiteral("Food")));

    const BudgetRow row = app.row();
    CHECK(row.dailyAllowance == QStringLiteral("$0.0005/day"));
    CHECK_FALSE(row.dailyAllowance.contains(QStringLiteral("≈")));
    CHECK(app.model.totalSpendingCents().toString() == QStringLiteral("0.9"));
    CHECK(app.model.remainingBudgetCents().toString() == QStringLiteral("0.1"));
}

TEST_CASE("a repeating daily amount below one cent is not displayed as zero") {
    AllowanceScreen app;
    app.seedFood(QStringLiteral("0.01"), app.today, QDate(2026, 11, 23));

    const BudgetRow row = app.row();
    CHECK(row.dailyAllowance == QStringLiteral("< $0.01/day"));
    CHECK(row.allowanceDetail.contains(QStringLiteral("$0.01 ÷ 3")));
    CHECK(app.model.remainingBudgetCents() == 1);
}

TEST_CASE("cancelling a denominator factor produces an exact finite daily amount") {
    AllowanceScreen app;
    // Nine cents over six days is exactly 1.5 cents per day, despite the factor 3.
    app.seedFood(QStringLiteral("0.09"), app.today, QDate(2026, 11, 26));

    CHECK(app.row().dailyAllowance == QStringLiteral("$0.015/day"));
}

TEST_CASE("a long exact fractional daily allowance preserves every significant digit") {
    AllowanceScreen app;
    app.seedFood(QStringLiteral("0.01"), app.today, QDate(2026, 11, 24));
    REQUIRE(app.controller.addExpense(QStringLiteral("0.00999"), app.today, QStringLiteral("Food")));

    CHECK(app.row().dailyAllowance == QStringLiteral("$0.0000025/day"));
    CHECK(app.model.remainingBudgetCents().toString() == QStringLiteral("0.001"));
}

TEST_CASE("a maximum-size budget's daily allowance keeps its exact significant digits") {
    AllowanceScreen app;
    app.seedFood(QStringLiteral("92233720368547758.07"), app.today, QDate(2026, 11, 22));

    CHECK(app.row().dailyAllowance == QStringLiteral("$46,116,860,184,273,879.035/day"));
    CHECK(app.model.remainingBudgetCents().toString() == QStringLiteral("9223372036854775807"));
}

TEST_CASE("the final budget day displays the whole remaining balance as daily allowance") {
    AllowanceScreen app;
    app.seedFood(QStringLiteral("200"), QDate(2026, 11, 1), app.today);
    REQUIRE(app.controller.addExpense(QStringLiteral("12.5025"), app.today, QStringLiteral("Food")));

    CHECK(app.row().dailyAllowance == QStringLiteral("$187.4975/day"));
}

TEST_CASE("a fully spent budget displays a zero daily allowance") {
    AllowanceScreen app;
    app.seedFood();
    REQUIRE(app.controller.addExpense(QStringLiteral("200"), app.today, QStringLiteral("Food")));

    CHECK(app.row().dailyAllowance == QStringLiteral("$0.00/day"));
}

TEST_CASE("an overspent budget displays a status instead of a negative daily suggestion") {
    AllowanceScreen app;
    app.seedFood();
    REQUIRE(app.controller.addExpense(QStringLiteral("201"), app.today, QStringLiteral("Food")));

    const BudgetRow row = app.row();
    CHECK(row.dailyAllowance == QStringLiteral("Over budget"));
    CHECK(row.allowanceDetail.contains(QStringLiteral("$1.00")));
    CHECK(app.model.remainingBudgetCents() == -100);
}

TEST_CASE("a future budget displays its not-started status") {
    AllowanceScreen app;
    app.seedFood(QStringLiteral("200"), QDate(2026, 11, 22), QDate(2026, 11, 25));

    const BudgetRow row = app.row();
    CHECK(row.dailyAllowance == QStringLiteral("Not started"));
    CHECK(row.allowanceDetail.contains(QStringLiteral("Nov 22, 2026")));
}

TEST_CASE("an expired budget displays its ended status") {
    AllowanceScreen app;
    app.seedFood(QStringLiteral("200"), QDate(2026, 11, 1), QDate(2026, 11, 20));

    CHECK(app.row().dailyAllowance == QStringLiteral("Period ended"));
}

TEST_CASE("legacy overlapping budgets display an ambiguous allowance status") {
    AllowanceScreen app;
    REQUIRE(app.model.restoreBudget({"Food", 20000, QDate(2026, 11, 1), QDate(2026, 11, 25)}));
    REQUIRE(app.model.restoreBudget({" food ", 3000, QDate(2026, 11, 20), QDate(2026, 11, 30)}));

    const BudgetScreen screen = app.controller.screen();
    REQUIRE(screen.budgets.size() == 2);
    CHECK(screen.budgets.at(0).dailyAllowance == QStringLiteral("Overlapping budgets"));
    CHECK(screen.budgets.at(1).dailyAllowance == QStringLiteral("Overlapping budgets"));
}

TEST_CASE("an invalid injected date makes the daily allowance unavailable") {
    AllowanceScreen app;
    app.seedFood();
    app.today = QDate();

    const BudgetRow row = app.row();
    CHECK(row.dailyAllowance == QStringLiteral("Unavailable"));
    CHECK_FALSE(row.allowanceDetail.isEmpty());
}

TEST_CASE("one screen uses a single clock reading for all its budget rows") {
    AllowanceScreen app;
    app.seedFood();
    REQUIRE(app.controller.createBudget(QStringLiteral("Transport"), QStringLiteral("50"),
                                        app.today, QDate(2026, 11, 25)));
    app.clockReads = 0;

    const BudgetScreen screen = app.controller.screen();

    REQUIRE(screen.budgets.size() == 2);
    CHECK(app.clockReads == 1);
    CHECK(screen.budgets.at(0).dailyAllowance == QStringLiteral("$40.00/day"));
    CHECK(screen.budgets.at(1).dailyAllowance == QStringLiteral("$10.00/day"));
}

TEST_CASE("checking for a new date does not redraw or report success on the same day") {
    AllowanceScreen app;
    app.seedFood();
    const auto screens = app.display.screens.size();
    const auto messages = app.display.messages.size();
    app.clockReads = 0;

    app.controller.refreshDailyAllowances();

    CHECK(app.clockReads == 1);
    CHECK(app.display.screens.size() == screens);
    CHECK(app.display.messages.size() == messages);
}

TEST_CASE("a date change refreshes the daily allowance without changing any money") {
    AllowanceScreen app;
    app.seedFood();
    REQUIRE(app.controller.addExpense(QStringLiteral("20"), app.today, QStringLiteral("Food")));
    const auto screens = app.display.screens.size();
    const auto messages = app.display.messages.size();
    app.today = app.today.addDays(1);
    app.clockReads = 0;

    app.controller.refreshDailyAllowances();

    CHECK(app.clockReads == 1);
    REQUIRE(app.display.screens.size() == screens + 1);
    CHECK(app.display.screens.back().budgets.at(0).dailyAllowance == QStringLiteral("$45.00/day"));
    CHECK(app.display.messages.size() == messages);
    CHECK(app.model.totalSpendingCents() == 2000);
    CHECK(app.model.remainingBudgetCents() == 18000);
}

TEST_CASE("the automatic date refresh changes a future budget into an active budget") {
    AllowanceScreen app;
    app.seedFood(QStringLiteral("200"), QDate(2026, 11, 22), QDate(2026, 11, 25));
    app.today = QDate(2026, 11, 22);

    app.controller.refreshDailyAllowances();

    CHECK(app.display.screens.back().budgets.at(0).dailyAllowance == QStringLiteral("$50.00/day"));
}

TEST_CASE("the automatic date refresh changes an active budget into an ended budget") {
    AllowanceScreen app;
    app.seedFood();
    app.today = QDate(2026, 11, 26);

    app.controller.refreshDailyAllowances();

    CHECK(app.display.screens.back().budgets.at(0).dailyAllowance == QStringLiteral("Period ended"));
}

TEST_CASE("a rejected expense preserves the visible daily allowance") {
    AllowanceScreen app;
    app.seedFood();
    const auto screens = app.display.screens.size();

    CHECK_FALSE(app.controller.addExpense(QStringLiteral("abc"), app.today, QStringLiteral("Food")));

    CHECK(app.display.screens.size() == screens);
    CHECK(app.display.screens.back().budgets.at(0).dailyAllowance == QStringLiteral("$40.00/day"));
    CHECK(app.row().dailyAllowance == QStringLiteral("$40.00/day"));
    CHECK(app.model.totalSpendingCents() == 0);
}

TEST_CASE("a date-only refresh preserves an outstanding delete confirmation") {
    AllowanceScreen app;
    app.seedFood();
    REQUIRE(app.controller.addExpense(QStringLiteral("20"), app.today, QStringLiteral("Food")));
    REQUIRE(app.controller.requestDeleteExpense(0));
    app.today = app.today.addDays(1);

    app.controller.refreshDailyAllowances();

    REQUIRE(app.controller.resolveDelete(DeleteChoice::Delete));
    CHECK(app.model.expenses().isEmpty());
    CHECK(app.display.screens.back().budgets.at(0).dailyAllowance == QStringLiteral("$50.00/day"));
}

TEST_CASE("a date-only refresh preserves an outstanding budget conflict question") {
    AllowanceScreen app;
    app.seedFood();
    CHECK_FALSE(app.controller.createBudget(QStringLiteral("Food"), QStringLiteral("250"),
                                            QDate(2026, 11, 21), QDate(2026, 11, 25)));
    REQUIRE(app.display.conflicts.size() == 1);
    app.today = app.today.addDays(1);

    app.controller.refreshDailyAllowances();

    REQUIRE(app.controller.resolveBudgetConflict(ConflictChoice::UpdateExisting));
    CHECK(app.model.budgets().at(0).amountCents == 25000);
    CHECK(app.display.screens.back().budgets.at(0).dailyAllowance == QStringLiteral("$62.50/day"));
}
