{{/*
The NF's config: the generated files/seal.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "seal.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/seal.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
