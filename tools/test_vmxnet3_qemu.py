#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run the vmxnet3 profile against a packaged ReliefOS system."""

from test_multi_nic_qemu import main


if __name__ == "__main__":
    main(default_profile="vmxnet3")
