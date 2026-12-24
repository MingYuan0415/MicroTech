# Severity and requested scoring

Prioritize by consequence, frequency and persistence. Give each finding a
task step, the input, observed evidence, a remedy and a way to retest it.
Mark unobserved behaviour as unverified.

| Severity | Effect |
| --- | --- |
| 4 | Task blocked, data lost or an irreversible action without protection |
| 3 | Recurring failure, wrong choice or difficult recovery |
| 2 | Avoidable effort, delay or confusion |
| 1 | Local polish with little effect on completion |
| 0 | Preference or no demonstrated issue |

For a requested Nielsen score, assess status, language, control, consistency,
prevention, recognition, flexibility, relevance, recovery and help. Rate
quality from 0 (unusable) to 4 (excellent), separately from issue severity.
Explain material scores, mark inapplicable items and identify missing evidence.
Normalize assessed scores to 40 with `10 × sum / assessed_count`. Report
coverage alongside the score and omit a total when nothing was assessed.
