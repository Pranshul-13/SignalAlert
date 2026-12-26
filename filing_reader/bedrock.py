"""Language models on Amazon Bedrock. The only file that needs boto3 or an AWS account.

Credentials come from the usual places, such as the variable AWS_BEARER_TOKEN_BEDROCK. This program
never reads, prints or saves them.
"""

import json


class Bedrock:
    def __init__(self, model, region, temperature=None, use_schema=True, client=None):
        if client is None:
            import boto3  # noqa: PLC0415
            from botocore.config import Config  # noqa: PLC0415

            # New accounts have low limits, so waiting and trying again is normal.
            retries = {"mode": "adaptive", "max_attempts": 10}
            config = Config(retries=retries, read_timeout=300)
            client = boto3.client("bedrock-runtime", region_name=region, config=config)
        self.client = client
        self.model = model
        self.temperature = temperature
        self.use_schema = use_schema

    def settings(self):
        """Everything that can change a reply, besides the messages."""
        return {
            "model": self.model,
            "temperature": self.temperature,
            "use_schema": self.use_schema,
        }

    def ask(self, system, message, schema, max_tokens):
        """Returns the reply as {"text", "stopped", "input_tokens", "output_tokens"}."""
        request = {
            "modelId": self.model,
            "system": [{"text": system}],
            "messages": [{"role": "user", "content": [{"text": message}]}],
            "inferenceConfig": {"maxTokens": max_tokens},
        }
        if self.temperature is not None:
            request["inferenceConfig"]["temperature"] = self.temperature
        if self.use_schema:
            form = {"name": "figures", "schema": json.dumps(schema)}
            request["outputConfig"] = {
                "textFormat": {"type": "json_schema", "structure": {"jsonSchema": form}}
            }
        response = self.client.converse(**request)
        # Models that reason return blocks without text as well.
        blocks = response["output"]["message"]["content"]
        return {
            "text": "".join(block.get("text", "") for block in blocks),
            "stopped": response["stopReason"],
            "input_tokens": response["usage"]["inputTokens"],
            "output_tokens": response["usage"]["outputTokens"],
        }
