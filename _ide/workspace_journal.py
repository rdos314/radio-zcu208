# 2026-12-07T22:10:55.951780
import vitis

client = vitis.create_client()
client.set_workspace(path="radio-zcu208")

vitis.dispose()

