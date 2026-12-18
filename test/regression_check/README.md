# Regression check

Finds out which existing functions are protected by the tests. It breaks one function at a time in a
test-only copy of the code, and runs the tests that reach it until one fails. A function whose loss
no test notices needs a new test before its code is changed.

## Running

Requires Docker, about 10 GB of disk space, and up to 2 GB of memory per job while building.

```bash
test/regression_check/run restrictions_validation 16
```

The second argument is the number of jobs. The results are in one file,
`build_regression_check/restrictions_validation.txt`. Setting `TESTS` to a list of tests runs only
those tests.

## Parts

Each part has two files:

| File | Contents |
|---|---|
| `<part>.patch` | Adds the fault switches. It is applied only to the test-only copy of the code |
| `<part>.faults` | The names of the faults |

| Part | Code |
|---|---|
| `restrictions_validation` | `restrictionbuilder.cc`, `graphvalidator.cc`, and the writing of tiles and bins in `graphtilebuilder.cc` |

## Adding a part

In the patch, call `fault("<name>")` where the function has its effect, and skip the effect when it
returns true. The call also records that the test reached the function.
