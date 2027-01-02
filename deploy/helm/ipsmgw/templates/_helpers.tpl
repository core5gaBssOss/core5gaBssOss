{{/*
The NF's config: the generated files/ipsmgw.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "ipsmgw.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/ipsmgw.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
