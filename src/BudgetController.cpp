#include "BudgetController.h"

#include "BudgetModel.h"
#include "BudgetStore.h"
#include "DecimalCents.h"

#include <QLocale>

#include <algorithm>
#include <numeric>
#include <optional>
#include <tuple>
#include <utility>

namespace {
// Exact dollars from exact cents: "$1,234.50", "$12.345", "-$0.005". Shifting the
// decimal point in digits keeps fractions of a cent that a double would round.
QString formatMoney(const DecimalCents &cents) {
    QString dollars = cents.toDollarsString();
    const bool negative = dollars.startsWith(QLatin1Char('-'));
    if (negative) dollars.remove(0, 1);

    const qsizetype point = dollars.indexOf(QLatin1Char('.'));
    QString whole = point < 0 ? dollars : dollars.left(point);
    const QString fraction = point < 0 ? QString() : dollars.mid(point + 1);
    for (qsizetype i = whole.size() - 3; i > 0; i -= 3) whole.insert(i, QLatin1Char(','));

    return (negative ? QStringLiteral("-$") : QStringLiteral("$")) + whole + QLatin1Char('.') +
           fraction.leftJustified(2, QLatin1Char('0'));
}

QString formatDate(const QDate &date) {
    return date.toString(QStringLiteral("MMM d, yyyy"));
}

// Long division using bounded additions, so even a large day count cannot overflow.
int divideDigit(quint64 &remainder, int digit, quint64 divisor) {
    const quint64 previous = remainder;
    remainder = 0;
    int quotient = 0;
    for (int i = 0; i < 10; ++i) {
        if (remainder >= divisor - previous) {
            remainder -= divisor - previous;
            ++quotient;
        } else {
            remainder += previous;
        }
    }
    for (int i = 0; i < digit; ++i) {
        if (remainder == divisor - 1) {
            remainder = 0;
            ++quotient;
        } else {
            ++remainder;
        }
    }
    return quotient;
}

QString formatDailyAverage(const DecimalCents &remaining, qint64 days) {
    const QString dollars = remaining.toDollarsString();
    const qsizetype point = dollars.indexOf(QLatin1Char('.'));
    const QString whole = point < 0 ? dollars : dollars.left(point);
    const QString fraction = point < 0 ? QString() : dollars.mid(point + 1);
    const quint64 divisor = static_cast<quint64>(days);
    quint64 remainder = 0;
    QString quotient;
    QString decimal;
    for (QChar digit : whole)
        quotient += QChar('0' + divideDigit(remainder, digit.digitValue(), divisor));
    for (QChar digit : fraction)
        decimal += QChar('0' + divideDigit(remainder, digit.digitValue(), divisor));
    while (quotient.size() > 1 && quotient.startsWith(QLatin1Char('0'))) quotient.remove(0, 1);

    // A reduced denominator with only factors 2 and 5 has a terminating decimal.
    quint64 reduced = divisor / std::gcd(divisor, remainder);
    while (reduced % 2 == 0) reduced /= 2;
    while (reduced % 5 == 0) reduced /= 5;
    const bool approximate = reduced != 1;
    if (approximate) {
        while (decimal.size() < 2)
            decimal += QChar('0' + divideDigit(remainder, 0, divisor));
        // Only the guidance display is shortened; its exact ratio is in the tooltip.
        decimal = decimal.left(2);
        if (quotient == QStringLiteral("0") && decimal == QStringLiteral("00"))
            return QStringLiteral("< $0.01/day");
    } else {
        while (remainder != 0)
            decimal += QChar('0' + divideDigit(remainder, 0, divisor));
        while (decimal.size() > 2 && decimal.endsWith(QLatin1Char('0'))) decimal.chop(1);
        decimal = decimal.leftJustified(2, QLatin1Char('0'));
    }
    for (qsizetype i = quotient.size() - 3; i > 0; i -= 3)
        quotient.insert(i, QLatin1Char(','));
    return (approximate ? QStringLiteral("\u2248 $") : QStringLiteral("$")) + quotient +
           QLatin1Char('.') + decimal + QStringLiteral("/day");
}

void setDailyAllowance(BudgetRow &row, const Budget &budget,
                       const std::optional<DailySpendingAllowance> &allowance) {
    if (!allowance) {
        row.dailyAllowance = QStringLiteral("Unavailable");
        row.allowanceDetail = QStringLiteral("A valid budget and current date are required.");
        return;
    }
    switch (allowance->status) {
    case DailySpendingAllowance::Status::NotStarted:
        row.dailyAllowance = QStringLiteral("Not started");
        row.allowanceDetail = QStringLiteral("Starts %1.").arg(formatDate(budget.startDate));
        return;
    case DailySpendingAllowance::Status::Ended:
        row.dailyAllowance = QStringLiteral("Period ended");
        row.allowanceDetail = QStringLiteral("Ended %1. %2 remaining in this budget period.")
                                  .arg(formatDate(budget.endDate), formatMoney(allowance->remainingCents));
        return;
    case DailySpendingAllowance::Status::Ambiguous:
        row.dailyAllowance = QStringLiteral("Overlapping budgets");
        row.allowanceDetail = QStringLiteral(
            "Another budget for this category shares these dates. Resolve the overlap "
            "before calculating a daily allowance so expenses are not counted twice.");
        return;
    case DailySpendingAllowance::Status::Active:
        break;
    }
    if (allowance->remainingCents.isNegative()) {
        row.dailyAllowance = QStringLiteral("Over budget");
        row.allowanceDetail = QStringLiteral("Over budget by %1. No additional daily allowance.")
                                  .arg(formatMoney(DecimalCents(0) - allowance->remainingCents));
        return;
    }
    row.dailyAllowance = formatDailyAverage(allowance->remainingCents, allowance->daysLeft);
    row.allowanceDetail = QStringLiteral(
        "%1 remaining \u00b7 %2 %3 left, including today and the end date.\n"
        "Exact daily average: %1 \u00f7 %2 %3.\n"
        "Uses this category's expenses in this budget period up to today; "
        "future and uncategorized expenses are excluded.\n"
        "\u2248 marks a shortened estimate; stored balances are never rounded or changed.")
                              .arg(formatMoney(allowance->remainingCents))
                              .arg(allowance->daysLeft)
                              .arg(allowance->daysLeft == 1 ? QStringLiteral("day")
                                                           : QStringLiteral("days"));
}
}

BudgetController::BudgetController(BudgetModel &model, std::function<QDate()> dateProvider)
    : model_(model), dateProvider_(std::move(dateProvider)) {
    if (!dateProvider_) dateProvider_ = QDate::currentDate;
}

void BudgetController::setDisplay(BudgetDisplay *display) {
    display_ = display;
    if (display_) showCurrentScreen(dateProvider_());
}

void BudgetController::setStore(BudgetStore *store) { store_ = store; }

bool BudgetController::loadSaved() {
    // The pending indices point into the model this load replaces.
    pending_.reset();
    pendingDelete_.reset();
    if (!store_) return true;
    QString error;
    if (!store_->load(model_, &error)) {
        if (display_)
            display_->showMessage(QStringLiteral("Saved data could not be loaded: ") + error, true);
        return false;
    }
    if (display_) showCurrentScreen(dateProvider_());
    return true;
}

BudgetScreen BudgetController::screen() const {
    return screenForDate(dateProvider_());
}

void BudgetController::showCurrentScreen(const QDate &today) {
    lastAllowanceDate_ = today;
    if (display_) display_->showScreen(screenForDate(today));
}

void BudgetController::refreshDailyAllowances() {
    const QDate today = dateProvider_();
    if (!display_ || (lastAllowanceDate_ && *lastAllowanceDate_ == today)) return;
    showCurrentScreen(today);
}

BudgetScreen BudgetController::screenForDate(const QDate &today) const {
    BudgetScreen result;
    result.totalBudget = formatMoney(DecimalCents(model_.totalCents()));
    result.totalSpending = formatMoney(model_.totalSpendingCents());
    result.remaining = formatMoney(model_.remainingBudgetCents());

    // Per day is display-only and keeps the existing rounded-currency behaviour.
    const QLocale usEnglish(QLocale::English, QLocale::UnitedStates);
    for (qsizetype index : shownBudgetOrder()) {
        const Budget &budget = model_.budgets().at(index);
        BudgetRow row{budget.category, formatMoney(DecimalCents(budget.amountCents)),
                       formatDate(budget.startDate) + QStringLiteral(" to ") +
                           formatDate(budget.endDate),
                       usEnglish.toCurrencyString(budget.amountPerDay()), {}, {}};
        setDailyAllowance(row, budget, model_.dailySpendingAllowance(index, today));
        result.budgets.append(row);
    }

    for (qsizetype index : shownExpenseOrder()) {
        const Expense &expense = model_.expenses().at(index);
        result.expenses.append({formatDate(expense.date), formatMoney(expense.amountCents),
                                expense.category.isEmpty() ? QStringLiteral("Uncategorized")
                                                           : expense.category});
    }
    return result;
}

QVector<qsizetype> BudgetController::shownBudgetOrder() const {
    QVector<qsizetype> order(model_.budgets().size());
    std::iota(order.begin(), order.end(), 0);
    return order;
}

QVector<qsizetype> BudgetController::shownExpenseOrder() const {
    // Newest date first; on the same date the later entry (higher index) comes first.
    const QVector<Expense> &expenses = model_.expenses();
    QVector<qsizetype> order(expenses.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&expenses](qsizetype a, qsizetype b) {
        const QDate &dateA = expenses.at(a).date;
        const QDate &dateB = expenses.at(b).date;
        return dateA != dateB ? dateA > dateB : a > b;
    });
    return order;
}

bool BudgetController::createBudget(const QString &category, const QString &amountText,
                                    const QDate &startDate, const QDate &endDate) {
    QString error;
    qsizetype conflictIndex = -1;
    const std::optional<qint64> cents = BudgetModel::parseBudgetAmount(amountText, &error);
    const bool added =
        cents && model_.addBudget({category, *cents, startDate, endDate}, &error, &conflictIndex);
    if (conflictIndex < 0) return commitAndShow(added, error, QStringLiteral("Budget added."));

    // Nothing changed, so nothing is saved; the display's answer decides what happens next.
    // Only one question is open at a time, so this one replaces a pending delete.
    pendingDelete_.reset();
    pending_ = PendingBudget{conflictIndex, category, *cents, startDate, endDate};
    const Budget &existing = model_.budgets().at(conflictIndex);
    if (display_) {
        display_->askBudgetConflict(QStringLiteral("You already have a %1 budget of %2 for %3 to %4.")
                                        .arg(existing.category,
                                             formatMoney(DecimalCents(existing.amountCents)),
                                             formatDate(existing.startDate),
                                             formatDate(existing.endDate)));
    }
    return false;
}

bool BudgetController::resolveBudgetConflict(ConflictChoice choice) {
    const std::optional<PendingBudget> pending = std::exchange(pending_, std::nullopt);
    if (!pending) return false;
    switch (choice) {
    case ConflictChoice::UpdateExisting: {
        QString error;
        const bool replaced = model_.replaceBudget(
            pending->conflictIndex,
            {pending->category, pending->amountCents, pending->startDate, pending->endDate},
            &error);
        return commitAndShow(replaced, error, QStringLiteral("Budget updated."));
    }
    case ConflictChoice::ChooseAnotherCategory:
        if (display_)
            display_->showMessage(QStringLiteral("Choose another category for this budget."), false);
        return true;
    case ConflictChoice::Cancel:
        if (display_) display_->showMessage(QStringLiteral("Budget not added."), false);
        return true;
    }
    return false;
}

bool BudgetController::updateBudgetAmount(int row, const QString &amountText) {
    QString error;
    const std::optional<qint64> cents = BudgetModel::parseBudgetAmount(amountText, &error);
    const bool updated = cents && model_.updateBudgetAmount(row, *cents, &error);
    return commitAndShow(updated, error, QStringLiteral("Budget amount updated."));
}

bool BudgetController::addExpense(const QString &amountText, const QDate &date,
                                  const QString &category) {
    QString error;
    const bool saved = model_.addExpense(amountText, date, category, &error);
    return commitAndShow(saved, error, QStringLiteral("Expense saved."));
}

bool BudgetController::requestDeleteBudget(int shownRow) {
    if (pendingDelete_) return false;  // the first question stays the one being answered
    const QVector<qsizetype> order = shownBudgetOrder();
    if (shownRow < 0 || shownRow >= order.size())
        return commitAndShow(false, QStringLiteral("Choose a budget to delete."), QString());

    const qsizetype index = order.at(shownRow);
    const Budget &budget = model_.budgets().at(index);
    return askDelete(*deleteCandidate(PendingDelete::Kind::Budget, index),
                     QStringLiteral("Delete the %1 budget of %2 for %3 to %4?")
                         .arg(budget.category, formatMoney(DecimalCents(budget.amountCents)),
                              formatDate(budget.startDate), formatDate(budget.endDate)));
}

bool BudgetController::requestDeleteExpense(int shownRow) {
    if (pendingDelete_) return false;  // the first question stays the one being answered
    const QVector<qsizetype> order = shownExpenseOrder();
    if (shownRow < 0 || shownRow >= order.size())
        return commitAndShow(false, QStringLiteral("Choose an expense to delete."), QString());

    const qsizetype index = order.at(shownRow);
    const Expense &expense = model_.expenses().at(index);
    return askDelete(*deleteCandidate(PendingDelete::Kind::Expense, index),
                     QStringLiteral("Delete the %1 expense of %2 on %3?")
                         .arg(expense.category.isEmpty() ? QStringLiteral("uncategorized")
                                                         : expense.category,
                              formatMoney(expense.amountCents), formatDate(expense.date)));
}

bool BudgetController::resolveDelete(DeleteChoice choice) {
    const std::optional<PendingDelete> pending = std::exchange(pendingDelete_, std::nullopt);
    // A copy that no longer matches means the item moved, so deleting by index could
    // remove something the user never confirmed.
    const auto stillAtIndex = [this](const PendingDelete &named) {
        const auto fields = [](const PendingDelete &item) {
            return std::tie(item.category, item.amountCents, item.startDate, item.endDate);
        };
        const std::optional<PendingDelete> current = deleteCandidate(named.kind, named.index);
        return current && fields(*current) == fields(named);
    };
    const bool cancelled = pending && choice == DeleteChoice::Cancel;
    if (!pending || cancelled || !stillAtIndex(*pending)) {
        if (display_) display_->showMessage(QStringLiteral("Nothing was deleted."), false);
        return cancelled;
    }

    QString error;
    if (pending->kind == PendingDelete::Kind::Budget) {
        const bool removed = model_.removeBudget(pending->index, &error);
        return commitAndShow(removed, error, QStringLiteral("Budget deleted."));
    }
    const bool removed = model_.removeExpense(pending->index, &error);
    return commitAndShow(removed, error, QStringLiteral("Expense deleted."));
}

std::optional<BudgetController::PendingDelete>
BudgetController::deleteCandidate(PendingDelete::Kind kind, qsizetype index) const {
    if (kind == PendingDelete::Kind::Budget) {
        if (index < 0 || index >= model_.budgets().size()) return std::nullopt;
        const Budget &budget = model_.budgets().at(index);
        return PendingDelete{kind, index, budget.category,
                             DecimalCents(budget.amountCents).toString(), budget.startDate,
                             budget.endDate};
    }
    if (index < 0 || index >= model_.expenses().size()) return std::nullopt;
    const Expense &expense = model_.expenses().at(index);
    return PendingDelete{kind, index, expense.category, expense.amountCents.toString(),
                         expense.date, QDate()};
}

// Nothing changes until the display's answer comes back through resolveDelete.
bool BudgetController::askDelete(const PendingDelete &candidate, const QString &question) {
    // Only one question is open at a time, so this one replaces a pending duplicate question.
    pending_.reset();
    pendingDelete_ = candidate;
    if (display_) display_->askDeleteConfirmation(question);
    return true;
}

// On success, saves the change, then shows the new screen and a confirmation, or the save
// error. A failed save does not undo the change, so the action still succeeds. On failure,
// nothing is saved and only the error is shown.
bool BudgetController::commitAndShow(bool succeeded, const QString &error,
                              const QString &successMessage) {
    // Every action ends here, and any action ends a pending question.
    pending_.reset();
    pendingDelete_.reset();
    if (!succeeded) {
        if (display_) display_->showMessage(error, true);
        return false;
    }
    QString saveError;
    const bool saved = !store_ || store_->save(model_, &saveError);
    if (display_) {
        showCurrentScreen(dateProvider_());
        if (saved)
            display_->showMessage(successMessage, false);
        else
            display_->showMessage(QStringLiteral("Your change was not saved: ") + saveError, true);
    }
    return true;
}
