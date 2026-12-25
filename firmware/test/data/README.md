# Recording for the tests

`audi_q8_2019.csv` is an excerpt of `slow_to_0.csv` from [robbederks/q8_flexray_dumps](https://github.com/robbederks/q8_flexray_dumps), commit `2465ada`: its header line and lines 23 to 2511, unchanged. FlexRay channel A of a 2019 Audi Q8, 2489 frames, 64 whole cycles of 5 ms, 0.32 s. [MIT](LICENSE), copyright (c) 2020 robbederks.

It was chosen because it holds the longest gap without a frame in that file, the longest frames and one full turn of the cycle counter. The end fits the start, so the tests can repeat it.

According to its README, the recording was made with a logic analyzer on the bus of the power steering. It says nothing about how well this board receives.
