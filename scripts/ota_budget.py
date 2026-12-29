"""Production Zigbee OTA budgets, independent of signed slot capacity."""


def verify_ota_budget(model, profile, size):
    limit = {"FBE_TH_1": 300, "FBE_WD_1": 350, "FBE_WD_2": 350}[model]
    if profile == "prod" and size >= limit * 1024:
        raise ValueError(f"{model} production OTA must be below {limit} KiB")
